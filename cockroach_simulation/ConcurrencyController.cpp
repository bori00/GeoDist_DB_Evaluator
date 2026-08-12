#include "ConcurrencyController.h"
#include <algorithm>

ConcurrencyController::ConcurrencyController() : deadlock_detector_(1337) {}

ConcurrencyController::ConcurrencyController(uint32_t seed) : deadlock_detector_(seed) {}

std::vector<TxnStatusChange> ConcurrencyController::RequestRead(const TxnPtr& txn, uint32_t region_id) {
    if (txn->status == TxnStatus::ABORTED) {
        return {{txn, TxnEventStatus::ABORTED, 0.0}};
    }

    double max_pushed_timestamp = txn->start_timestamp;

    // Inspect read keys for region_id (ignore keys in other regions)
    for (const auto& key : txn->read_keys) {
        if (key.region != region_id) {
            continue;
        }

        KeyData& kd = key_table_[key];
        
        // 1. Check for higher timestamps (> start_ts) within uncertainty window (<= uncertainty_window_end_ms_)
        auto upper_it = kd.mvcc_history.upper_bound(txn->start_timestamp);
        for (auto it = upper_it; it != kd.mvcc_history.end(); ++it) {
            double ts = it->first;
            if (ts <= txn->uncertainty_window_end_ms_) {
                max_pushed_timestamp = std::max(max_pushed_timestamp, ts + 0.000001);
            } else {
                // Future writes beyond uncertainty window do not trigger read uncertainty push
                break;
            }
        }
    }

    // Rule: Read Refresh first. If a timestamp push is required, return READ_REFRESH_NEEDED_FOR_READ immediately
    if (max_pushed_timestamp > txn->start_timestamp) {
        return {{txn, TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ, max_pushed_timestamp}};
    }

    std::unordered_set<TxnPtr> blockers;

    // 2. Only if no timestamp push is needed, check for stalling on lower uncommitted intents
    for (const auto& key : txn->read_keys) {
        if (key.region != region_id) {
            continue;
        }

        KeyData& kd = key_table_[key];
        auto lower_it = kd.mvcc_history.lower_bound(txn->start_timestamp);
        if (lower_it != kd.mvcc_history.begin()) {
            --lower_it; // Points to the highest timestamp strictly lower than start_ts
            const TxnPtr& writer = lower_it->second.writer;

            if (writer && writer != txn && writer->status == TxnStatus::ACTIVE) {
                blockers.insert(writer);
            }
        }
    }

    // If uncommitted intents exist on read keys -> stall reader and register dependencies
    if (!blockers.empty()) {
        BlockedTxnInfo info;
        info.txn = txn;
        info.stall_type = StallType::STALLED_ON_READ;
        info.region_id = region_id;
        info.remaining_blockers_count = static_cast<int>(blockers.size());

        blocked_txns_[txn] = info;

        for (const auto& blocker : blockers) {
            dependents_of_[blocker].push_back(txn);
        }

        // Stalled transactions are not reported to the client
        return {};
    }

    // No timestamp push, no stall -> Read succeeds! Update latest_read_timestamp for keys in region_id
    for (const auto& key : txn->read_keys) {
        if (key.region == region_id) {
            KeyData& kd = key_table_[key];
            kd.latest_read_timestamp = std::max(kd.latest_read_timestamp, txn->start_timestamp);
        }
    }

    return {{txn, TxnEventStatus::READ_SUCCESS, txn->start_timestamp}};
}

std::vector<TxnStatusChange> ConcurrencyController::OnTxnFinalized(const TxnPtr& finalized_txn) {
    if (!finalized_txn) {
        return {};
    }

    // Remove from deadlock detector graph
    deadlock_detector_.RemoveNode(finalized_txn);

    std::vector<TxnStatusChange> status_changes;

    // Notify dependents waiting on finalized_txn
    auto dep_it = dependents_of_.find(finalized_txn);
    if (dep_it != dependents_of_.end()) {
        auto dependents_copy = dep_it->second;
        dependents_of_.erase(dep_it);

        for (const auto& weak_dep : dependents_copy) {
            auto dep_txn = weak_dep.lock();
            if (!dep_txn || dep_txn->status == TxnStatus::ABORTED) {
                continue;
            }

            auto block_it = blocked_txns_.find(dep_txn);
            if (block_it != blocked_txns_.end()) {
                BlockedTxnInfo& info = block_it->second;
                info.remaining_blockers_count--;

                if (info.remaining_blockers_count <= 0) {
                    StallType stall_type = info.stall_type;
                    uint32_t reg_id = info.region_id;

                    blocked_txns_.erase(block_it);

                    // Re-evaluate transaction when all blockers resolve!
                    if (stall_type == StallType::STALLED_ON_READ) {
                        auto reeval_changes = RequestRead(dep_txn, reg_id);
                        status_changes.insert(status_changes.end(), reeval_changes.begin(), reeval_changes.end());
                    }
                }
            }
        }
    }

    return status_changes;
}

const KeyData* ConcurrencyController::GetKeyData(const Key& key) const {
    auto it = key_table_.find(key);
    if (it != key_table_.end()) {
        return &it->second;
    }
    return nullptr;
}

KeyData* ConcurrencyController::GetKeyDataMutable(const Key& key) {
    return &key_table_[key];
}

const BlockedTxnInfo* ConcurrencyController::GetBlockedTxnInfo(const TxnPtr& txn) const {
    auto it = blocked_txns_.find(txn);
    if (it != blocked_txns_.end()) {
        return &it->second;
    }
    return nullptr;
}

void ConcurrencyController::Clear() {
    key_table_.clear();
    blocked_txns_.clear();
    dependents_of_.clear();
    deadlock_detector_.Clear();
}

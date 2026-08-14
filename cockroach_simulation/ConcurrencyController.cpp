#include "ConcurrencyController.h"
#include <algorithm>

ConcurrencyController::ConcurrencyController() : deadlock_detector_(1337) {}

ConcurrencyController::ConcurrencyController(uint32_t seed) : deadlock_detector_(seed) {}

std::optional<TxnStatusChange> ConcurrencyController::RequestRead(const TxnPtr& txn, uint32_t region_id) {
    if (txn->GetStatus() == TxnStatus::ABORTED) {
        return TxnStatusChange{txn, TxnEventStatus::ABORTED, 0.0};
    }

    double max_pushed_timestamp = txn->commit_timestamp;

    // Inspect read keys for region_id (ignore keys in other regions)
    for (const auto& key : txn->read_keys) {
        if (key.region != region_id) {
            continue;
        }

        KeyData& kd = key_table_[key];
        
        // 1. Check for higher timestamps (> commit_ts) within uncertainty window (<= uncertainty_window_end_ms_)
        auto upper_it = kd.mvcc_history.upper_bound(txn->commit_timestamp);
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
    if (max_pushed_timestamp > txn->commit_timestamp) {
        return TxnStatusChange{txn, TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ, max_pushed_timestamp};
    }

    // Region requires no read refresh: mark latest read timestamp on every key in region_id (even if stalled)
    for (const auto& key : txn->read_keys) {
        if (key.region == region_id) {
            KeyData& kd = key_table_[key];
            kd.latest_read_timestamp = std::max(kd.latest_read_timestamp, txn->commit_timestamp);
        }
    }

    // If txn already had blockers recorded for this region, remove txn from their read_dependents_of_
    auto block_txn_it = read_blocked_txns_.find(txn);
    if (block_txn_it != read_blocked_txns_.end()) {
        auto reg_it = block_txn_it->second.regional_blockers.find(region_id);
        if (reg_it != block_txn_it->second.regional_blockers.end()) {
            for (const auto& old_blocker : reg_it->second) {
                auto dep_it = read_dependents_of_.find(old_blocker);
                if (dep_it != read_dependents_of_.end()) {
                    dep_it->second.erase(txn->txn_id);
                    if (dep_it->second.empty()) {
                        read_dependents_of_.erase(dep_it);
                    }
                }
            }
            reg_it->second.clear();
        }
    }

    std::unordered_set<TxnPtr> blockers;

    // 2. Only if no timestamp push is needed, check for stalling on lower uncommitted intents
    for (const auto& key : txn->read_keys) {
        if (key.region != region_id) {
            continue;
        }

        KeyData& kd = key_table_[key];
        auto lower_it = kd.mvcc_history.lower_bound(txn->commit_timestamp);
        if (lower_it != kd.mvcc_history.begin()) {
            --lower_it; // Points to the highest timestamp strictly lower than commit_ts
            const TxnPtr& writer = lower_it->second.writer;

            if (writer && writer != txn && writer->GetStatus() == TxnStatus::ACTIVE) {
                blockers.insert(writer);
            }
        }
    }

    // If uncommitted intents exist on read keys in region_id -> stall reader and register read dependencies
    if (!blockers.empty()) {
        ReadBlockedTxnInfo& info = read_blocked_txns_[txn];
        info.txn = txn;
        info.regional_blockers[region_id] = blockers;

        for (const auto& blocker : blockers) {
            read_dependents_of_[blocker][txn->txn_id] = txn;
        }

        // Stalled transactions return std::nullopt (no client notification)
        return std::nullopt;
    }

    // No timestamp push, no stall in region_id!
    // Clean up read_blocked_txns_ entry if txn is no longer blocked across any region
    if (block_txn_it != read_blocked_txns_.end() && !block_txn_it->second.IsBlocked()) {
        read_blocked_txns_.erase(block_txn_it);
    }

    // Read succeeds in region_id! Record successfully read keys for region_id
    for (const auto& key : txn->read_keys) {
        if (key.region == region_id) {
            txn->successfully_read_keys.insert(key);
        }
    }

    return TxnStatusChange{txn, TxnEventStatus::READ_SUCCESS, txn->commit_timestamp};
}

std::optional<TxnStatusChange> ConcurrencyController::RequestRead(const TxnPtr& txn) {
    if (txn->GetStatus() == TxnStatus::ABORTED) {
        return TxnStatusChange{txn, TxnEventStatus::ABORTED, 0.0};
    }

    // Clear pending read refresh status when a new global readRequest is initiated
    auto block_it = read_blocked_txns_.find(txn);
    if (block_it != read_blocked_txns_.end()) {
        block_it->second.is_read_refresh_requested = false;
    }

    // Collect all distinct regions present in txn->read_keys
    std::vector<uint32_t> regions;
    for (const auto& key : txn->read_keys) {
        if (std::find(regions.begin(), regions.end(), key.region) == regions.end()) {
            regions.push_back(key.region);
        }
    }

    if (regions.empty()) {
        return TxnStatusChange{txn, TxnEventStatus::READ_SUCCESS, txn->commit_timestamp};
    }

    bool any_refresh_needed = false;
    bool any_stalled = false;
    double max_pushed_timestamp = txn->commit_timestamp;

    for (uint32_t reg_id : regions) {
        auto reg_res = RequestRead(txn, reg_id);
        if (!reg_res.has_value()) {
            any_stalled = true;
        } else if (reg_res->status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ) {
            any_refresh_needed = true;
            max_pushed_timestamp = std::max(max_pushed_timestamp, reg_res->new_pushed_timestamp);
        }
    }

    // Priority 1: Read Refresh Needed in any region
    if (any_refresh_needed) {
        ReadBlockedTxnInfo& info = read_blocked_txns_[txn];
        info.txn = txn;
        info.is_read_refresh_requested = true;
        return TxnStatusChange{txn, TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ, max_pushed_timestamp};
    }

    // Priority 2: Stalled in any region -> std::nullopt
    if (any_stalled) {
        return std::nullopt;
    }

    // Priority 3: All regions succeeded
    return TxnStatusChange{txn, TxnEventStatus::READ_SUCCESS, txn->commit_timestamp};
}

std::vector<TxnStatusChange> ConcurrencyController::RequestWrite(const TxnPtr& txn, uint32_t region_id) {
    if (txn->GetStatus() == TxnStatus::ABORTED) {
        return {{txn, TxnEventStatus::ABORTED, 0.0}};
    }

    double max_pushed_timestamp = txn->commit_timestamp;

    // 1. Check for RW Anti-Dependencies AND Higher COMMITTED Timestamp Writes
    for (const auto& key : txn->write_keys) {
        if (key.region != region_id) {
            continue;
        }

        auto it = key_table_.find(key);
        if (it != key_table_.end()) {
            const KeyData& kd = it->second;

            // Check RW Anti-Dependency (latest_read_timestamp)
            if (kd.latest_read_timestamp > txn->commit_timestamp) {
                max_pushed_timestamp = std::max(max_pushed_timestamp, kd.latest_read_timestamp + 0.000001);
            }

            // Check for higher COMMITTED timestamp writes in mvcc_history (> commit_timestamp)
            auto upper_it = kd.mvcc_history.upper_bound(txn->commit_timestamp);
            for (auto hist_it = upper_it; hist_it != kd.mvcc_history.end(); ++hist_it) {
                double ts = hist_it->first;
                const TxnPtr& writer = hist_it->second.writer;
                if (writer && writer->GetStatus() == TxnStatus::COMMITTED) {
                    max_pushed_timestamp = std::max(max_pushed_timestamp, ts + 0.000001);
                }
            }
        }
    }

    // If timestamp push is required (due to latest reader OR higher write), return READ_REFRESH_NEEDED_FOR_WRITE immediately
    if (max_pushed_timestamp > txn->commit_timestamp) {
        return {{txn, TxnEventStatus::READ_REFRESH_NEEDED_FOR_WRITE, max_pushed_timestamp}};
    }

    std::unordered_set<TxnPtr> blockers;
    std::vector<TxnStatusChange> abort_changes;

    // 2. Check for Write-Write (WW) conflicts on active uncommitted write intents with lower timestamps (< commit_timestamp)
    for (const auto& key : txn->write_keys) {
        if (key.region != region_id) {
            continue;
        }

        KeyData& kd = key_table_[key];
        
        auto lower_bound_it = kd.mvcc_history.lower_bound(txn->commit_timestamp);
        auto r_start = std::make_reverse_iterator(lower_bound_it);
        auto r_end = kd.mvcc_history.rend();

        for (auto r_it = r_start; r_it != r_end; ++r_it) {
            const TxnPtr& writer = r_it->second.writer;
            if (writer) {
                if (writer->GetStatus() == TxnStatus::COMMITTED) {
                    // First committed transaction going backwards -> older committed versions are superseded
                    break;
                }
                if (writer != txn && writer->GetStatus() == TxnStatus::ACTIVE) {
                    // Add Wait-For edge in DeadlockDetector
                    auto aborts = deadlock_detector_.AddEdge(txn, writer);
                    for (const auto& aborted_txn : aborts) {
                        deadlock_aborts_count_++;
                        abort_changes.push_back({aborted_txn, TxnEventStatus::ABORTED, 0.0});
                        if (aborted_txn == txn) {
                            // Current transaction was selected as deadlock victim!
                            return abort_changes;
                        }
                    }
                    blockers.insert(writer);
                }
            }
        }
    }

    // If uncommitted write intents exist -> register per-region write dependencies
    if (!blockers.empty()) {
        BlockedTxnInfo info;
        info.txn = txn;
        info.region_id = region_id;
        info.remaining_blockers_count = static_cast<int>(blockers.size());

        write_blocked_txns_[region_id][txn] = info;

        for (const auto& blocker : blockers) {
            write_dependents_of_[region_id][blocker].push_back(txn);
        }

        return abort_changes;
    }

    // No push, no deadlock abort, no stall -> Write intent succeeds for region_id!
    for (const auto& key : txn->write_keys) {
        if (key.region == region_id) {
            KeyData& kd = key_table_[key];
            kd.mvcc_history[txn->commit_timestamp] = MvccValue{txn};
        }
    }

    abort_changes.push_back({txn, TxnEventStatus::WRITE_SUCCESS_IN_REGION, txn->commit_timestamp});
    return abort_changes;
}

bool ConcurrencyController::VerifyReadRefreshSuccessful(const TxnPtr& txn, double target_timestamp) {
    double start_ts = txn->commit_timestamp;

    // Check ONLY keys that were successfully read prior to this push attempt
    for (const auto& key : txn->successfully_read_keys) {
        auto it = key_table_.find(key);
        if (it == key_table_.end()) {
            continue;
        }

        const KeyData& kd = it->second;
        auto upper_it = kd.mvcc_history.upper_bound(start_ts);
        if (upper_it != kd.mvcc_history.end() && upper_it->first <= target_timestamp) {
            // Key read prior to push was updated in (commit_timestamp, target_timestamp] -> Read Refresh Fails!
            return false;
        }
    }

    return true; // No updates occurred on previously read keys -> Read Refresh Succeeds!
}

std::vector<TxnStatusChange> ConcurrencyController::OnTxnFinalized(const TxnPtr& finalized_txn) {
    if (!finalized_txn) {
        return {};
    }

    // Remove from deadlock detector graph
    deadlock_detector_.RemoveNode(finalized_txn);

    // Erase finalized_txn itself from read and write blocked maps
    read_blocked_txns_.erase(finalized_txn);
    for (auto& [reg_id, block_map] : write_blocked_txns_) {
        block_map.erase(finalized_txn);
    }

    std::vector<TxnStatusChange> status_changes;

    // 1. Notify dependents waiting on finalized_txn for READ stalls (global)
    auto read_dep_it = read_dependents_of_.find(finalized_txn);
    if (read_dep_it != read_dependents_of_.end()) {
        auto dependents_copy = read_dep_it->second;
        read_dependents_of_.erase(read_dep_it);

        for (const auto& [dep_id, weak_dep] : dependents_copy) {
            auto dep_txn = weak_dep.lock();
            if (!dep_txn || dep_txn->GetStatus() == TxnStatus::ABORTED) {
                continue;
            }

            auto block_it = read_blocked_txns_.find(dep_txn);
            if (block_it != read_blocked_txns_.end()) {
                ReadBlockedTxnInfo& info = block_it->second;

                // Erase finalized_txn from all regional blocker sets for dep_txn
                for (auto& [reg_id, reg_blockers] : info.regional_blockers) {
                    if (reg_blockers.erase(finalized_txn) > 0) {
                        // If all blockers in this region are finalized, mark its keys as successfully read
                        if (reg_blockers.empty()) {
                            for (const auto& key : dep_txn->read_keys) {
                                if (key.region == reg_id) {
                                    dep_txn->successfully_read_keys.insert(key);
                                }
                            }
                        }
                    }
                }

                if (!info.IsBlocked()) {
                    read_blocked_txns_.erase(block_it);

                    // Re-evaluate global RequestRead when all read blockers across all regions resolve!
                    auto reeval_res = RequestRead(dep_txn);
                    if (reeval_res.has_value()) {
                        status_changes.push_back(*reeval_res);
                    }
                }
            }
        }
    }

    // 2. Notify dependents waiting on finalized_txn for WRITE stalls (per-region)
    for (auto& [reg_id, dep_map] : write_dependents_of_) {
        auto write_dep_it = dep_map.find(finalized_txn);
        if (write_dep_it != dep_map.end()) {
            auto dependents_copy = write_dep_it->second;
            dep_map.erase(write_dep_it);

            for (const auto& weak_dep : dependents_copy) {
                auto dep_txn = weak_dep.lock();
                if (!dep_txn || dep_txn->GetStatus() == TxnStatus::ABORTED) {
                    continue;
                }

                auto block_map_it = write_blocked_txns_.find(reg_id);
                if (block_map_it != write_blocked_txns_.end()) {
                    auto block_it = block_map_it->second.find(dep_txn);
                    if (block_it != block_map_it->second.end()) {
                        BlockedTxnInfo& info = block_it->second;
                        info.remaining_blockers_count--;

                        if (info.remaining_blockers_count <= 0) {
                            block_map_it->second.erase(block_it);

                            // Re-evaluate regional RequestWrite when write blockers resolve!
                            auto reeval_changes = RequestWrite(dep_txn, reg_id);
                            status_changes.insert(status_changes.end(), reeval_changes.begin(), reeval_changes.end());
                        }
                    }
                }
            }
        }
    }

    return status_changes;
}

std::vector<TxnStatusChange> ConcurrencyController::RemoveTxnWriteIntents(const TxnPtr& txn) {
    if (!txn) {
        return {};
    }

    for (const auto& key : txn->write_keys) {
        auto it = key_table_.find(key);
        if (it != key_table_.end()) {
            KeyData& kd = it->second;
            for (auto hist_it = kd.mvcc_history.begin(); hist_it != kd.mvcc_history.end(); ) {
                if (hist_it->second.writer == txn) {
                    hist_it = kd.mvcc_history.erase(hist_it);
                } else {
                    ++hist_it;
                }
            }
        }
    }

    // TODO: is it correct to pretend that the txn is finalised here?
    return OnTxnFinalized(txn);
}

void ConcurrencyController::GarbageCollectMVCC(double watermark_timestamp) {
    for (auto& [key, kd] : key_table_) {
        auto& history = kd.mvcc_history;
        if (history.empty()) continue;

        // Find first element with timestamp > watermark_timestamp
        auto upper = history.upper_bound(watermark_timestamp);

        // If no element <= watermark_timestamp exists, nothing to clean up
        if (upper == history.begin()) {
            continue;
        }

        // The element immediately preceding 'upper' is the latest version <= watermark_timestamp.
        // We keep this element (at most 1 entry <= watermark_timestamp per key).
        auto keep_it = std::prev(upper);

        // Erase all older entries before keep_it
        if (keep_it != history.begin()) {
            history.erase(history.begin(), keep_it);
        }
    }
}

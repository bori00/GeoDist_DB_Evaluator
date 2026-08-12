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
        
        // Update latest reader timestamp on key
        kd.latest_read_timestamp = std::max(kd.latest_read_timestamp, txn->start_timestamp);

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

    bool is_stalled = false;

    // 2. Only if no timestamp push is needed, check for stalling on lower uncommitted intents.
    // Note: Readers do NOT hold locks, so RW conflicts cannot form deadlock cycles.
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
                is_stalled = true;
                break;
            }
        }
    }

    // If uncommitted intents exist on read keys -> stall reader (no client notification for stalled txns)
    if (is_stalled) {
        return {};
    }

    // No timestamp push, no stall -> Read succeeds
    return {{txn, TxnEventStatus::READ_SUCCESS, txn->start_timestamp}};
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

void ConcurrencyController::Clear() {
    key_table_.clear();
    deadlock_detector_.Clear();
}

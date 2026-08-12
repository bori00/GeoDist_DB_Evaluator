#include "ConcurrencyController.h"
#include <algorithm>

ConcurrencyController::ConcurrencyController() : deadlock_detector_(1337) {}

ConcurrencyController::ConcurrencyController(uint32_t seed) : deadlock_detector_(seed) {}

ReadResult ConcurrencyController::RequestRead(const TxnPtr& txn, uint32_t region_id) {
    if (txn->status == TxnStatus::ABORTED) {
        return {ReadResultStatus::ABORTED, 0.0, nullptr, {}};
    }

    double max_pushed_timestamp = txn->start_timestamp;
    TxnPtr stalling_writer = nullptr;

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

    // Rule: Read Refresh first. If a timestamp push is required, return REFRESH_REQUIRED immediately
    if (max_pushed_timestamp > txn->start_timestamp) {
        return {ReadResultStatus::REFRESH_REQUIRED, max_pushed_timestamp, nullptr, {}};
    }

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
                if (!stalling_writer) {
                    stalling_writer = writer;
                }
            }
        }
    }

    // If no timestamp push, but uncommitted intent exists -> stall reader
    if (stalling_writer) {
        auto aborts = deadlock_detector_.AddEdge(txn, stalling_writer);

        // Check if deadlock detector selected current txn as abort victim
        for (const auto& aborted_txn : aborts) {
            if (aborted_txn == txn) {
                txn->status = TxnStatus::ABORTED;
                return {ReadResultStatus::ABORTED, txn->start_timestamp, stalling_writer, aborts};
            }
        }

        return {ReadResultStatus::STALLED, txn->start_timestamp, stalling_writer, aborts};
    }

    // No timestamp push, no stall -> Read succeeds
    return {ReadResultStatus::SUCCESS, txn->start_timestamp, nullptr, {}};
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

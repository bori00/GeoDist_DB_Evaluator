#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include <unordered_set>
#include <string>
#include <optional>
#include "simulations/core/workload/Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

enum class TxnStatus {
    ACTIVE,
    STAGING,
    COMMITTED,
    ABORTED
};

class Simulator;

struct Transaction {
private:
    TxnStatus status_{TxnStatus::ACTIVE};

    void SetStatus(TxnStatus s) { status_ = s; }

    friend class Simulator;

    static std::vector<uint32_t> ExtractDistinctWriteRegions(const std::vector<Key>& keys) {
        std::vector<uint32_t> regions;
        for (const auto& k : keys) {
            if (std::find(regions.begin(), regions.end(), k.region) == regions.end()) {
                regions.push_back(k.region);
            }
        }
        return regions;
    }

public:
    TxnStatus GetStatus() const { return status_; }

    TxnId txn_id{0};
    size_t category_index{0};
    double original_start_timestamp{0.0}; // Initial start timestamp (fixed across retries)
    double start_timestamp{0.0}; // Current attempt HLC read timestamp
    double commit_timestamp{0.0}; // HLC commit timestamp
    double uncertainty_window_end_ms_{0.0}; // Uncertainty window boundary: commit_timestamp + max_clock_offset
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};
    
    TxnCategory category;
    uint32_t home_region_id{0};
    
    const std::vector<Key> read_keys;
    const std::vector<Key> write_keys;
    const std::vector<uint32_t> write_regions;
    std::unordered_set<Key> successfully_read_keys; // Keys successfully read prior to current step
    
    int attempt_count{1};
    uint32_t read_refresh_for_write_count{0};
    
    // Per-key write phase completion tracking
    const int total_write_keys_count{0};
    int completed_write_keys_count{0};

    bool IsWritePhaseComplete() const {
        return total_write_keys_count > 0 && 
               completed_write_keys_count == total_write_keys_count;
    }

    /// Explicit arguments for the same reason as the constructor: a defaulted max offset here
    /// would silently override the environment's on every retry.
    Transaction CreateRetryTxn(double retry_timestamp, double max_clock_offset_ms,
                               double retry_clock_error) const {
        return Transaction(
            txn_id,
            category,
            original_start_timestamp,
            retry_timestamp,
            home_region_id,
            max_clock_offset_ms,
            category_index,
            read_keys,
            write_keys,
            attempt_count + 1,
            retry_timestamp + retry_clock_error
        );
    }
    
    Transaction() = default;
    /// Every argument is explicit: a defaulted one here would let the commit timestamp, and with
    /// it the uncertainty window, fall back to true time without anyone noticing.
    Transaction(TxnId id,
                TxnCategory cat,
                double original_start_time,
                double start_time,
                uint32_t home_region,
                double max_clock_offset_ms,
                size_t cat_idx,
                std::vector<Key> r_keys,
                std::vector<Key> w_keys,
                int attempt,
                double commit_time)
        : txn_id(id),
          category_index(cat_idx),
          original_start_timestamp(original_start_time),
          start_timestamp(start_time),
          commit_timestamp(commit_time),
          // Anchored at the HLC-assigned timestamp, not at true time: the interval is
          // [commit_ts, commit_ts + max_offset], so it carries this clock's error with it.
          uncertainty_window_end_ms_(commit_time + max_clock_offset_ms),
          status_(TxnStatus::ACTIVE),
          category(std::move(cat)),
          home_region_id(home_region),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          write_regions(ExtractDistinctWriteRegions(write_keys)),
          attempt_count(attempt),
          total_write_keys_count(static_cast<int>(write_keys.size())) {}
};


#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include <string>
#include <optional>
#include "Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

enum class TxnStatus {
    ACTIVE,
    COMMITTED,
    ABORTED
};

struct Transaction {
    TxnId txn_id{0};
    double start_timestamp{0.0}; // HLC read timestamp
    double commit_timestamp{0.0}; // HLC commit timestamp
    double uncertainty_window_end_ms_{0.0}; // Uncertainty window boundary: start_timestamp + max_clock_offset
    TxnStatus status{TxnStatus::ACTIVE};
    
    TxnCategory category;
    uint32_t home_region_id{0};
    
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;
    std::vector<Key> successfully_read_keys; // Keys successfully read prior to current step
    
    int attempt_count{1};
    
    // Regional write phase completion tracking
    int total_write_regions_count{0};
    int completed_write_regions_count{0};

    bool IsWritePhaseComplete() const {
        return total_write_regions_count > 0 && 
               completed_write_regions_count == total_write_regions_count;
    }
    
    Transaction() = default;
    Transaction(TxnId id, TxnCategory cat, double start_time = 0.0, uint32_t home_region = 0, double max_clock_offset_ms = 500.0)
        : txn_id(id),
          start_timestamp(start_time),
          commit_timestamp(start_time),
          uncertainty_window_end_ms_(start_time + max_clock_offset_ms),
          status(TxnStatus::ACTIVE),
          category(std::move(cat)),
          home_region_id(home_region) {}
};


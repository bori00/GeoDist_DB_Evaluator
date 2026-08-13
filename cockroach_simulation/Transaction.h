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

class Simulator;

struct Transaction {
private:
    TxnStatus status_{TxnStatus::ACTIVE};

    void SetStatus(TxnStatus s) { status_ = s; }

    friend class Simulator;

public:
    TxnStatus GetStatus() const { return status_; }

    TxnId txn_id{0};
    size_t category_index{0};
    double original_start_timestamp{0.0}; // Initial start timestamp (fixed across retries)
    double start_timestamp{0.0}; // Current attempt HLC read timestamp
    double commit_timestamp{0.0}; // HLC commit timestamp
    double uncertainty_window_end_ms_{0.0}; // Uncertainty window boundary: start_timestamp + max_clock_offset
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};
    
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

    Transaction CreateRetryTxn(double new_timestamp, double max_clock_offset_ms = 500.0) const {
        Transaction retry_txn;
        retry_txn.txn_id = txn_id;
        retry_txn.category_index = category_index;
        retry_txn.original_start_timestamp = original_start_timestamp;
        retry_txn.start_timestamp = new_timestamp;
        retry_txn.commit_timestamp = new_timestamp;
        retry_txn.uncertainty_window_end_ms_ = new_timestamp + max_clock_offset_ms;
        retry_txn.status_ = TxnStatus::ACTIVE;
        retry_txn.category = category;
        retry_txn.home_region_id = home_region_id;
        retry_txn.read_keys = read_keys;
        retry_txn.write_keys = write_keys;
        retry_txn.successfully_read_keys = {};
        retry_txn.attempt_count = attempt_count + 1;
        retry_txn.total_write_regions_count = 0;
        retry_txn.completed_write_regions_count = 0;
        return retry_txn;
    }
    
    Transaction() = default;
    Transaction(TxnId id, TxnCategory cat, double start_time, uint32_t home_region, double max_clock_offset_ms, size_t cat_idx)
        : txn_id(id),
          category_index(cat_idx),
          original_start_timestamp(start_time),
          start_timestamp(start_time),
          commit_timestamp(start_time),
          uncertainty_window_end_ms_(start_time + max_clock_offset_ms),
          status_(TxnStatus::ACTIVE),
          category(std::move(cat)),
          home_region_id(home_region) {}
};


#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "simulations/core/workload/Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

enum class TxnStatus {
    ACTIVE,
    PREPARED,
    ABORTED,
    COMMITTED
};

struct Transaction {
    TxnId txn_id{0};
    size_t category_index{0};
    uint32_t home_region_id{0};
    const double start_timestamp{0.0};
    mutable std::optional<double> end_timestamp;
    TxnStatus status{TxnStatus::ACTIVE};
    std::vector<TxnStatus> status_known_to_region;
    bool is_multi_region{false};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    std::map<uint32_t, double> kRWSetRegionToSnapshot;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> in_RW_conflicts;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> out_RW_conflicts;

    double original_start_time_ms{0.0};
    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    Transaction() = default;
    Transaction(TxnId id,
                TxnCategory cat,
                std::vector<Key> r_keys = {},
                std::vector<Key> w_keys = {},
                double start_time = 0.0,
                size_t cat_idx = 0,
                size_t num_regions = 1)
        : txn_id(id),
          category_index(cat_idx),
          home_region_id(cat.home_region_id),
          start_timestamp(start_time),
          original_start_time_ms(start_time),
          status(TxnStatus::ACTIVE),
          status_known_to_region(num_regions, TxnStatus::ACTIVE),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          in_RW_conflicts(num_regions),
          out_RW_conflicts(num_regions),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(1) {
        set_is_multi_region();
    }

    static std::shared_ptr<Transaction> CreateRetryTxn(const std::shared_ptr<Transaction>& old_txn, double retry_time) {
        auto new_txn = std::make_shared<Transaction>(
            old_txn->txn_id,
            old_txn->category,
            old_txn->read_keys,
            old_txn->write_keys,
            retry_time,
            old_txn->category_index,
            old_txn->in_RW_conflicts.size()
        );
        new_txn->original_start_time_ms = old_txn->original_start_time_ms;
        new_txn->attempt_count = old_txn->attempt_count + 1;
        return new_txn;
    }

    void clear_in_RW_conflicts() {
        for (auto& set : in_RW_conflicts) {
            set.clear();
        }
    }

    void clear_out_RW_conflicts() {
        for (auto& set : out_RW_conflicts) {
            set.clear();
        }
    }

private:
    void set_is_multi_region() {
        is_multi_region = false;
        bool has_first = false;
        uint32_t first_region = 0;

        for (const auto& k : read_keys) {
            if (!has_first) {
                first_region = k.region;
                has_first = true;
            } else if (k.region != first_region) {
                is_multi_region = true;
                return;
            }
        }

        for (const auto& k : write_keys) {
            if (!has_first) {
                first_region = k.region;
                has_first = true;
            } else if (k.region != first_region) {
                is_multi_region = true;
                return;
            }
        }
    }
};

struct AbortedTxnRegions {
    std::shared_ptr<Transaction> txn;
    std::set<uint32_t> regions;
};

// Keyed by txn_id, not by shared_ptr: pointer keys order by heap address, which
// differs per process, and this map is iterated to enqueue abort/retry events.
// Only one attempt per id can appear here -- earlier attempts are ABORTED and
// skipped. That does not hold for the long-lived conflict/lock sets.
using AbortMap = std::unordered_map<TxnId, AbortedTxnRegions>;

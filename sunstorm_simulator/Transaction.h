#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>
#include "Key.h"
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
    mutable bool is_aborted{false};
    TxnStatus status{TxnStatus::ACTIVE};
    bool is_multi_region{false};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    std::map<uint32_t, double> kRWSetRegionToSnapshot;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> in_RW_conflicts;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> out_RW_conflicts;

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
          status(TxnStatus::ACTIVE),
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

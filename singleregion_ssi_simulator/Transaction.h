#pragma once

#include <cstddef>
#include <cstdint>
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
    const double start_timestamp{0.0};
    double original_start_time_ms{0.0};
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};
    TxnStatus status{TxnStatus::ACTIVE};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    std::unordered_set<std::shared_ptr<Transaction>> in_RW_conflicts;
    std::unordered_set<std::shared_ptr<Transaction>> out_RW_conflicts;

    Transaction() = default;
    Transaction(TxnId id,
                TxnCategory cat,
                std::vector<Key> r_keys = {},
                std::vector<Key> w_keys = {},
                double start_time = 0.0,
                size_t cat_idx = 0,
                double orig_start_time = -1.0)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          original_start_time_ms(orig_start_time >= 0.0 ? orig_start_time : start_time),
          status(TxnStatus::ACTIVE),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(1) {}
};

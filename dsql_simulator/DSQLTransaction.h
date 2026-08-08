#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include "DSQLKey.h"
#include "DSQLTxnCategory.h"

using DSQLTxnId = uint64_t;

struct DSQLTransaction {
    DSQLTxnId txn_id{0};
    size_t category_index{0};
    const double start_timestamp{0.0};
    const double original_start_time_ms{0.0};
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};

    DSQLTxnCategory category;
    std::vector<DSQLKey> read_keys;
    std::vector<DSQLKey> write_keys;

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    DSQLTransaction() = default;
    DSQLTransaction(DSQLTxnId id,
                    DSQLTxnCategory cat,
                    std::vector<DSQLKey> r_keys = {},
                    std::vector<DSQLKey> w_keys = {},
                    double start_time = 0.0,
                    size_t cat_idx = 0,
                    double orig_start_time = -1.0)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          original_start_time_ms(orig_start_time < 0.0 ? start_time : orig_start_time),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(1) {}
};

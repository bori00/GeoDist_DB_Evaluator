#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>
#include "simulations/core/workload/Key.h"
#include "SelectMode.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

struct Transaction {
    TxnId txn_id{0};
    size_t category_index{0};
    const double start_timestamp{0.0};
    const double original_start_time_ms{0.0};
    mutable std::optional<double> end_timestamp;
    /// Set by the adjudicators when a transaction with writes commits.
    mutable std::optional<double> t_commit;
    mutable bool is_aborted{false};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    /// Region of the query processor running the transaction, whose clock stamps it.
    uint32_t home_region_id{0};
    /// The snapshot its reads are served at (PR_dsql_clocks.md §3.1).
    double t_read{0.0};

    /// Read wait of this attempt (PR_dsql_clocks.md §3.1).
    mutable double read_stall_ms{0.0};
    /// Commit wait of the committing attempt (PR_dsql_clocks.md §3.2); 0 until it commits.
    mutable double commit_wait_ms{0.0};

    // The remote adjudicators' votes (PR_dsql_per_region.md), set when they validate.
    /// Whether a remote adjudicator rejected its segment.
    mutable bool remote_vote_failed{false};
    /// The highest commit timestamp a remote adjudicator proposed; a floor for T_commit.
    mutable double remote_t_commit_proposal{-std::numeric_limits<double>::infinity()};

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    Transaction() = default;
    /// Every argument is mandatory, so a retry cannot silently drop one.
    Transaction(TxnId id,
                TxnCategory cat,
                std::vector<Key> r_keys,
                std::vector<Key> w_keys,
                double start_time,
                size_t cat_idx,
                double orig_start_time,
                uint32_t home_region,
                double read_timestamp,
                int attempt)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          original_start_time_ms(orig_start_time),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          home_region_id(home_region),
          t_read(read_timestamp),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(attempt) {}

    /// The keys a commit stamps: the written ones, plus the read ones under FOR UPDATE.
    std::vector<Key> GetUpdatedKeys(SelectMode select_mode) const {
        if (select_mode != SelectMode::kForUpdate) return write_keys;
        std::vector<Key> keys = write_keys;
        keys.insert(keys.end(), read_keys.begin(), read_keys.end());
        return keys;
    }
};

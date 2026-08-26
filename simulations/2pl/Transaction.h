#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>
#include "simulations/core/workload/Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

struct Transaction {
    TxnId txn_id{0};
    size_t category_index{0};
    const double start_timestamp{0.0};
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};
    bool is_sent_remotely{false};
    /// Region whose clock stamps this transaction. A transaction touching exactly one region is
    /// homed there; one spanning several is homed in a region picked at random, standing in for a
    /// coordinator choice the workload does not model.
    uint32_t home_region_id{0};
    /// Commit wait still owed once the write phase is done: max(0, 2*epsilon - min_time_since_t_latest),
    /// with epsilon sampled per transaction from the environment. Held before the locks are
    /// released, so it extends this transaction's lock-holding window.
    double commit_wait_penalty_ms{0.0};

    /// Every field is explicit: a defaulted argument here silently dropped the commit wait from
    /// restarted transactions once already.
    Transaction(TxnId id,
                TxnCategory cat,
                std::vector<Key> r_keys,
                std::vector<Key> w_keys,
                double start_time,
                size_t cat_idx,
                bool sent_remotely,
                uint32_t home_region,
                double commit_wait_penalty)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(1),
          is_sent_remotely(sent_remotely),
          home_region_id(home_region),
          commit_wait_penalty_ms(commit_wait_penalty) {}

    /**
     * @brief Region a transaction over @p r_keys and @p w_keys is homed in.
     *
     * Draws from @p rng only when the transaction spans more than one region, so single-region
     * workloads consume the stream exactly as they did before home regions existed.
     */
    static uint32_t DeriveHomeRegion(const std::vector<Key>& r_keys, const std::vector<Key>& w_keys,
                                     uint32_t num_regions, std::mt19937& rng) {
        bool seen = false;
        uint32_t only_region = 0;
        for (const auto* keys : {&r_keys, &w_keys}) {
            for (const auto& k : *keys) {
                if (!seen) {
                    seen = true;
                    only_region = k.region;
                } else if (k.region != only_region) {
                    if (num_regions == 0) return 0;
                    return std::uniform_int_distribution<uint32_t>(0, num_regions - 1)(rng);
                }
            }
        }
        return seen ? only_region : 0;
    }
};

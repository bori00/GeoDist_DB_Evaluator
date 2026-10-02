#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <set>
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
    /// RO only: the snapshot it reads at, TT.now().latest of its home region on reaching the DB.
    std::optional<double> s_read;
    /// Writers, under RO tracking: the max s_prepare over its write keys, set once it is prepared.
    std::optional<double> s_commit;
    /// RO only: set by the simulator once the txn is done; the LockingSystem then drops its reads.
    bool ro_completed{false};
    /// RO only: keys not yet read in the home region, at a local leader or the local follower.
    std::set<Key> ro_unread_local;
    /// RO only: keys whose value has not yet reached the txn by any path.
    std::set<Key> ro_unread_any;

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

    /// Holds every write lock, so all its participants have prepared. Counted per txn rather than
    /// per region: a txn prepared in one region but still waiting in another stays woundable,
    /// which keeps wound-wait deadlock-free.
    bool IsPrepared() const {
        return !write_keys.empty() && write_keys_to_acquire_count_ == 0;
    }

    bool IsRO() const { return category.IsRO(); }

    // RO progress. An RO txn races two paths: local (every key read in its home region) and
    // remote-enabled (remote keys may also arrive from their remote leader). A local read counts
    // for both; a remote answer only for the remote-enabled one.

    void StartRoReads() {
        ro_unread_local.insert(read_keys.begin(), read_keys.end());
        ro_unread_any.insert(read_keys.begin(), read_keys.end());
    }
    void MarkRoKeyReadLocally(const Key& key) {
        ro_unread_local.erase(key);
        ro_unread_any.erase(key);
    }
    void MarkRoKeyArrivedFromRemoteLeader(const Key& key) { ro_unread_any.erase(key); }
    bool IsRoLocalReady() const { return ro_unread_local.empty(); }
    bool IsRoRemoteReady() const { return ro_unread_any.empty(); }

    /// Once completed: the keys whose winning read came from a remote leader -- those the local
    /// path had not read when the remote-enabled path won; none if the local path won.
    size_t RoKeysServedRemotely() const { return ro_unread_local.size(); }
    size_t RoKeysServedLocally() const { return read_keys.size() - RoKeysServedRemotely(); }
};

#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <stdexcept>
#include <cstdint>
#include <memory>
#include <optional>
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
    const double start_timestamp{0.0};
    /// T_start (PR_Siread.md): when this attempt's SI snapshot was taken, i.e. when it read -- or
    /// would have, for a write-only txn. Set by SSIManager::readRequest; a retry takes a fresh one.
    std::optional<double> t_start_ms;
    /// T_commit (PR_Siread.md): when this attempt became COMMITTED, i.e. durable, which is when it
    /// stops being an active reader. Still PREPARED before then. Set by the simulator.
    std::optional<double> t_commit_ms;
    double original_start_time_ms{0.0};
    mutable std::optional<double> end_timestamp;
    /// Aborted for good: the workload does not restart aborted txns. A retried attempt is
    /// replaced by its retry in the simulator's transaction list instead.
    mutable bool is_aborted{false};
    TxnStatus status{TxnStatus::ACTIVE};
    /// Region of the client that issued the txn; a remote one pays a WRTT per client attempt.
    uint32_t client_region_id{0};

    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    /// @throws std::logic_error before the snapshot is taken.
    double TStartMs() const {
        if (!t_start_ms) throw std::logic_error("T_start read before txn " + std::to_string(txn_id) + " took its snapshot");
        return *t_start_ms;
    }

    /// @throws std::logic_error unless the txn has committed.
    double TCommitMs() const {
        if (!t_commit_ms) throw std::logic_error("T_commit read before txn " + std::to_string(txn_id) + " committed");
        return *t_commit_ms;
    }

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    std::unordered_set<std::shared_ptr<Transaction>> in_RW_conflicts;
    /// Earliest T_commit of a writer this txn has an rw-antidependency to (this -> writer) that
    /// prepared while this txn was still ACTIVE or PREPARED. Recorded at the writer's prepare,
    /// as PREPARED always commits.
    std::optional<double> earliest_out_conflict_commit_ms;
    /// In the waiting queue of a key held by a PREPARED writer.
    bool waiting_for_writers{false};

    Transaction() = default;
    Transaction(TxnId id,
                   TxnCategory cat,
                   std::vector<Key> r_keys = {},
                   std::vector<Key> w_keys = {},
                   double start_time = 0.0,
                   size_t cat_idx = 0,
                   double orig_start_time = -1.0,
                   uint32_t client_region = 0,
                   int attempt = 1)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          original_start_time_ms(orig_start_time >= 0.0 ? orig_start_time : start_time),
          status(TxnStatus::ACTIVE),
          client_region_id(client_region),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(attempt) {}
};
/**
 * @brief Strict total order over transaction attempts.
 *
 * The conflict and lock sets are keyed by shared_ptr, i.e. by heap address,
 * which differs between processes. That is fine for membership, but any list
 * whose order reaches the simulation outcome must be ordered explicitly.
 *
 * txn_id alone is NOT unique: a retry reuses its predecessor's txn_id (see
 * TxnRetryArrival), so attempt_count breaks the tie. Together they identify an
 * attempt uniquely.
 */
struct AttemptLess {
    bool operator()(const std::shared_ptr<Transaction>& a,
                    const std::shared_ptr<Transaction>& b) const {
        if (!a || !b) return static_cast<bool>(b) && !a;
        if (a->txn_id != b->txn_id) return a->txn_id < b->txn_id;
        return a->attempt_count < b->attempt_count;
    }
};

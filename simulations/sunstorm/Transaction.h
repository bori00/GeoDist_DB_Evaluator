#pragma once

#include <cstddef>
#include <string>
#include <stdexcept>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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

    /// T_start per region (PR_Siread.md): this attempt's snapshot there. Taken by
    /// ConcurrencyController::ReadSnapshot at its home read -- on arrival for a single-region
    /// write-only txn -- and back-dated by WRTT/2 in remote regions.
    std::map<uint32_t, double> kRWSetRegionToSnapshot;
    /// T_commit (PR_Siread.md): when this attempt became COMMITTED, everywhere at once, which is
    /// when it stops being an active reader. Set by ConcurrencyController::Commit.
    std::optional<double> t_commit_ms;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> in_RW_conflicts;
    std::vector<std::unordered_set<std::shared_ptr<Transaction>>> out_RW_conflicts;
    /// Per region: earliest T_commit of a writer this txn has an rw-antidependency to there
    /// (this -> writer) that committed while this txn was still ACTIVE or PREPARED in that region.
    std::vector<std::optional<double>> earliest_out_conflict_commit_ms;

    double original_start_time_ms{0.0};
    /// T_start in @p region_id. @throws std::runtime_error before the snapshot is taken.
    double TStartMs(uint32_t region_id) const {
        auto it = kRWSetRegionToSnapshot.find(region_id);
        if (it == kRWSetRegionToSnapshot.end()) {
            throw std::runtime_error("Snapshot timestamp not found in kRWSetRegionToSnapshot for region " +
                                     std::to_string(region_id));
        }
        return it->second;
    }

    /// The earliest T_start over all regions. @throws std::runtime_error before the snapshot is taken.
    double EarliestTStartMs() const {
        if (kRWSetRegionToSnapshot.empty()) {
            throw std::runtime_error("T_start read before txn " + std::to_string(txn_id) + " took its snapshot");
        }
        double earliest = kRWSetRegionToSnapshot.begin()->second;
        for (const auto& [region, t] : kRWSetRegionToSnapshot) earliest = std::min(earliest, t);
        return earliest;
    }

    /// @throws std::logic_error unless the txn has committed.
    double TCommitMs() const {
        if (!t_commit_ms) throw std::logic_error("T_commit read before txn " + std::to_string(txn_id) + " committed");
        return *t_commit_ms;
    }

    /// Set once this attempt's abort has been recorded and its retry created. A multi-region
    /// attempt stays ACTIVE elsewhere until its Abort event (WRTT/2 later), so other regions can
    /// abort it again meanwhile; those must not record a second abort or spawn a second retry.
    bool abort_handled{false};
    /// Per region: in the waiting queue of a key there held by a PREPARED writer.
    std::vector<bool> waiting_for_writers;
    /// When this attempt was last woken from a waiting queue; 0.0 if never.
    double last_woken_ms{0.0};
    /// Known PREPARED writers this attempt's snapshot still waits for (Sunstorm_MRR_Opt_Plan.md).
    int pending_snapshot_blockers{0};
    /// Whether this attempt has stalled its snapshot; it stalls at most once.
    bool stalled_once{false};
    /// Whether this attempt has been PREPARED in some region, so it may have snapshot dependents.
    bool prepared_somewhere{false};
    /// Txns whose snapshot waits for this one, while PREPARED, to commit or abort.
    std::vector<std::shared_ptr<Transaction>> snapshot_dependents;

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
          earliest_out_conflict_commit_ms(num_regions),
          waiting_for_writers(num_regions, false),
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

/// (txn_id, attempt_count): one attempt. A retry starts before its multi-region predecessor is
/// ABORTED everywhere (that takes WRTT/2), so two attempts of one txn can be aborted in the same
/// step; keyed by txn_id alone, one overwrote the other, whose abort was lost and which then
/// stayed active forever.
using AttemptKey = std::pair<TxnId, int>;

struct AttemptKeyHash {
    size_t operator()(const AttemptKey& k) const {
        return std::hash<TxnId>{}(k.first) ^ (std::hash<int>{}(k.second) * 0x9E3779B97F4A7C15ULL);
    }
};

// Keyed by attempt, not by shared_ptr: pointer keys order by heap address, which differs per
// process, and this map is iterated to enqueue abort/retry events.
using AbortMap = std::unordered_map<AttemptKey, AbortedTxnRegions, AttemptKeyHash>;

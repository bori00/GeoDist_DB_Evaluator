#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include "AccessDataOfKey.h"
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "simulations/core/clocks/SyncedClock.h"
#include "Transaction.h"
#include "Workload.h"

class AdjudicatorSystem {
public:
    /// How far ahead of the adjudicator's latest a commit is stamped: the time for a commit, and
    /// the promise that follows it, to reach every region's storage through the Journal and the
    /// Crossbar and be saved to disk there (PR_dsql_clocks.md §2, point 3;
    /// PR_dsql_crossbar_delay.md).
    static constexpr double kTCommitFutureDeltaWRTTMultiplier = 1.0;
    static constexpr double kDiskWriteMs = 6.0;
    const double kTCommitFutureDelta{50.0};

    // access_data[table_name][region_id][key_id] -> AccessDataOfKey
    std::map<std::string, std::vector<std::vector<AccessDataOfKey>>> access_data;

    explicit AdjudicatorSystem(const Workload& wl)
        : kTCommitFutureDelta(kTCommitFutureDeltaWRTTMultiplier * wl.kWRTTMs + kDiskWriteMs +
                              wl.crossbar_delay_ms),
          clock_(wl.clock),
          num_regions_(wl.db.kNumRegions),
          select_mode_(wl.select_mode),
          last_t_commit_by_region_(wl.db.kNumRegions,
                                   -std::numeric_limits<double>::infinity()) {
        init_access_data(wl.db);
    }

    /**
     * @brief How long reads at @p t_read, issued at @p now_ms, wait for storage to be
     *        complete up to it (PR_dsql_clocks.md §3.1).
     *
     * Storage serves the read once every region's journal has promised past it. The promise it
     * holds from region a was issued Delta ago, and reads latest_a(now - Delta) + Delta.
     */
    double ReadStallMs(double t_read, double now_ms) const {
        // T_read - (latest_a(now - Delta) + Delta), written as leads over true time so a perfect
        // clock stalls exactly 0.
        const double read_ahead_ms = t_read - now_ms;
        double stall_ms = 0.0;
        for (uint32_t region = 0; region < num_regions_; ++region) {
            sim_core::ClockReading promise = clock_->At(region, now_ms - kTCommitFutureDelta);
            stall_ms = std::max(stall_ms, read_ahead_ms - promise.LatestAheadMs());
        }
        return stall_ms;
    }

private:
    /// Shared with the Workload.
    std::shared_ptr<const sim_core::SyncedClock> clock_;
    uint32_t num_regions_{0};
    /// Unless kNone, reads are validated like writes, and their adjudicators join the commit;
    /// with kForUpdate, they are also stamped.
    SelectMode select_mode_{SelectMode::kNone};
    /// The last T_commit used in each region, the floor for any later transaction involving it.
    std::vector<double> last_t_commit_by_region_;

    void init_access_data(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            access_data[table_name] = std::vector<std::vector<AccessDataOfKey>>(
                db.kNumRegions,
                std::vector<AccessDataOfKey>(table.kNumKeysPerRegion)
            );
        }
    }

public:

    AccessDataOfKey& GetAccessDataOfKey(const Key& key) {
        auto table_it = access_data.find(key.table_name);
        if (table_it == access_data.end()) {
            throw std::out_of_range("Table '" + key.table_name + "' not found in AdjudicatorSystem");
        }
        if (key.region >= table_it->second.size()) {
            throw std::out_of_range("Region " + std::to_string(key.region) + " out of bounds");
        }
        if (key.key_id >= table_it->second[key.region].size()) {
            throw std::out_of_range("Key ID " + std::to_string(key.key_id) + " out of bounds");
        }
        return table_it->second[key.region][key.key_id];
    }

    const AccessDataOfKey& GetAccessDataOfKey(const Key& key) const {
        auto table_it = access_data.find(key.table_name);
        if (table_it == access_data.end()) {
            throw std::out_of_range("Table '" + key.table_name + "' not found in AdjudicatorSystem");
        }
        if (key.region >= table_it->second.size()) {
            throw std::out_of_range("Region " + std::to_string(key.region) + " out of bounds");
        }
        if (key.key_id >= table_it->second[key.region].size()) {
            throw std::out_of_range("Key ID " + std::to_string(key.key_id) + " out of bounds");
        }
        return table_it->second[key.region][key.key_id];
    }

    // One adjudicator per region, each validating and stamping the keys homed there
    // (PR_dsql_per_region.md). A commit request reaches the remote adjudicators 0.5 WRTT before
    // the home one decides, and the decision reaches them 0.5 WRTT after it.

    /// Step 1, 0.5 WRTT before the decision: each remote region's adjudicator validates the keys
    /// of @p txn homed there -- the written ones, plus the read ones under a select mode. If they
    /// pass, it proposes a commit timestamp and claims the keys a commit stamps.
    void ValidateRemote(const Transaction& txn, double now_ms) {
        for (uint32_t region : RemoteRegions(txn)) {
            if (WrittenAfter(txn, region)) {
                txn.remote_vote_failed = true;
                continue;
            }
            double proposal = std::max(clock_->At(region, now_ms).Latest() + kTCommitFutureDelta,
                                       last_t_commit_by_region_[region]);
            last_t_commit_by_region_[region] = proposal;
            txn.remote_t_commit_proposal = std::max(txn.remote_t_commit_proposal, proposal);
            for (const auto& key : txn.GetUpdatedKeys(select_mode_)) {
                if (key.region == region) {
                    GetAccessDataOfKey(key).Claim(txn.txn_id, txn.attempt_count, proposal);
                }
            }
        }
    }

    /// Step 2, at the decision: the home adjudicator validates its own segment and counts the
    /// votes. Unless every segment passed, @p txn aborts. A committed writer gets its commit
    /// timestamp in txn.t_commit and on its home keys at once; the remote ones follow in
    /// NotifyRemote.
    bool Decide(const Transaction& txn, double now_ms) {
        if (txn.remote_vote_failed) return false;
        if (WrittenAfter(txn, txn.home_region_id)) return false;
        if (txn.write_keys.empty()) return true;
        double t_commit = CommitTimestampMs(txn, now_ms);
        last_t_commit_by_region_[txn.home_region_id] = t_commit;
        for (const auto& key : txn.GetUpdatedKeys(select_mode_)) {
            if (key.region == txn.home_region_id) {
                GetAccessDataOfKey(key).Resolve(txn.txn_id, txn.attempt_count, t_commit);
            }
        }
        txn.t_commit = t_commit;
        return true;
    }

    /// Step 3, 0.5 WRTT after the decision: the remote adjudicators learn it. A commit turns
    /// their claims into the last committed write at T_commit; an abort drops them.
    void NotifyRemote(const Transaction& txn, bool committed) {
        std::optional<double> t_commit = committed ? txn.t_commit : std::nullopt;
        for (const auto& key : txn.GetUpdatedKeys(select_mode_)) {
            if (key.region != txn.home_region_id) {
                GetAccessDataOfKey(key).Resolve(txn.txn_id, txn.attempt_count, t_commit);
            }
        }
        if (!t_commit) return;
        for (uint32_t region : RemoteRegions(txn)) {
            last_t_commit_by_region_[region] = std::max(last_t_commit_by_region_[region], *t_commit);
        }
    }

    /// Whether reads are validated and their adjudicators join the commit.
    bool LocksReads() const { return select_mode_ != SelectMode::kNone; }

    /// The keys the adjudicators validate: the written ones, plus the read ones under a select mode.
    std::vector<Key> ValidatedKeys(const Transaction& txn) const {
        if (!LocksReads()) return txn.write_keys;
        std::vector<Key> keys = txn.write_keys;
        keys.insert(keys.end(), txn.read_keys.begin(), txn.read_keys.end());
        return keys;
    }

    /// The regions other than the home one whose adjudicators @p txn involves, each once.
    std::vector<uint32_t> RemoteRegions(const Transaction& txn) const {
        std::vector<uint32_t> regions;
        for (const auto& key : ValidatedKeys(txn)) {
            if (key.region != txn.home_region_id &&
                std::find(regions.begin(), regions.end(), key.region) == regions.end()) {
                regions.push_back(key.region);
            }
        }
        return regions;
    }

    /// Whether @p txn involves any adjudicator outside its home region.
    bool InvolvesRemoteRegions(const Transaction& txn) const {
        for (const auto& key : ValidatedKeys(txn)) {
            if (key.region != txn.home_region_id) return true;
        }
        return false;
    }

    /// Whether any key of @p txn validated in @p region was written, or claimed, after its
    /// snapshot.
    bool WrittenAfter(const Transaction& txn, uint32_t region) const {
        for (const auto& key : ValidatedKeys(txn)) {
            if (key.region == region && GetAccessDataOfKey(key).WrittenAfter(txn.t_read)) {
                return true;
            }
        }
        return false;
    }

    /// T_commit of @p txn deciding at @p now_ms (PR_dsql_clocks.md §2, point 3): the home
    /// adjudicator clock's latest plus Delta, never below a timestamp its region already used
    /// nor below what a remote adjudicator proposed -- which is at least its region's last
    /// timestamp.
    ///
    /// The clock can step back at a sync, so the adjudicator enforces that it never moves time
    /// backwards itself ("can't move time backwards", paper §5.6).
    double CommitTimestampMs(const Transaction& txn, double now_ms) const {
        return std::max({clock_->At(txn.home_region_id, now_ms).Latest() + kTCommitFutureDelta,
                         last_t_commit_by_region_[txn.home_region_id],
                         txn.remote_t_commit_proposal});
    }

    /**
     * @brief How long the QP in @p qp_region_id holds the acknowledgement of a commit at
     *        @p t_commit, whose confirmation reaches it at @p confirmation_ms: until
     *        its earliest has passed T_commit (PR_dsql_clocks.md §3.2).
     */
    double CommitWaitMs(double t_commit, uint32_t qp_region_id,
                        double confirmation_ms) const {
        // T_commit - earliest_q(confirmation), with earliest as a lead over true time, so a
        // perfect clock waits exactly max(0, Delta - confirmation delay).
        sim_core::ClockReading qp = clock_->At(qp_region_id, confirmation_ms);
        return std::max(0.0, (t_commit - confirmation_ms) - qp.EarliestAheadMs());
    }
};

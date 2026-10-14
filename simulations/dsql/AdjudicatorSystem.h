#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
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
    /// the promise that follows it, to reach every region's storage through the Journal and be
    /// saved to disk there (PR_dsql_clocks.md §2, point 3).
    static constexpr double kTCommitFutureDeltaWRTTMultiplier = 1.0;
    static constexpr double kDiskWriteMs = 6.0;
    const double kTCommitFutureDelta{50.0};

    // access_data[table_name][region_id][key_id] -> AccessDataOfKey
    std::map<std::string, std::vector<std::vector<AccessDataOfKey>>> access_data;

    explicit AdjudicatorSystem(const Workload& wl)
        : kTCommitFutureDelta(kTCommitFutureDeltaWRTTMultiplier * wl.kWRTTMs + kDiskWriteMs),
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

    /// Commits @p txn, deciding at @p now_ms, unless a key it writes -- or, with
    /// a select mode, reads -- was committed after its snapshot. A committed writer gets
    /// its commit timestamp in txn.t_commit, as do its read keys under FOR UPDATE.
    bool AttemptCommit(const Transaction& txn, double now_ms) {
        if (CommittedAfter(txn.write_keys, txn.t_read)) return false;
        if (LocksReads() && CommittedAfter(txn.read_keys, txn.t_read)) return false;
        if (txn.write_keys.empty()) return true;
        double t_commit = CommitTimestampMs(txn, now_ms);
        for (const auto& key : txn.GetUpdatedKeys(select_mode_)) {
            GetAccessDataOfKey(key).last_commit_timestamp_ = t_commit;
        }
        last_t_commit_by_region_[txn.home_region_id] = t_commit;
        for (const auto& key : txn.write_keys) {
            last_t_commit_by_region_[key.region] = t_commit;
        }
        if (LocksReads()) {
            for (const auto& key : txn.read_keys) {
                last_t_commit_by_region_[key.region] = t_commit;
            }
        }
        txn.t_commit = t_commit;
        return true;
    }

    /// Whether reads are validated and their adjudicators join the commit.
    bool LocksReads() const { return select_mode_ != SelectMode::kNone; }

    /// Whether any of @p keys was committed after @p t_read.
    bool CommittedAfter(const std::vector<Key>& keys, double t_read) const {
        for (const auto& key : keys) {
            if (GetAccessDataOfKey(key).last_commit_timestamp_ > t_read) return true;
        }
        return false;
    }

    /// T_commit of @p txn deciding at @p now_ms (PR_dsql_clocks.md §2, point 3): the adjudicator
    /// clock's latest plus Delta, and never below a timestamp already used in a region the
    /// transaction involves -- its home region and those of the keys it writes, or, with
    /// a select mode, reads.
    ///
    /// The clock can step back at a sync, so the adjudicator enforces that it never moves time
    /// backwards itself ("can't move time backwards", paper §5.6).
    double CommitTimestampMs(const Transaction& txn, double now_ms) const {
        // The transaction is assumed to be adjudicated in its home region, so that region's clock
        // stamps it (PR_dsql_clocks.md §3.2).
        double t_commit =
            std::max(clock_->At(txn.home_region_id, now_ms).Latest() + kTCommitFutureDelta,
                     last_t_commit_by_region_[txn.home_region_id]);
        for (const auto& key : txn.write_keys) {
            t_commit = std::max(t_commit, last_t_commit_by_region_[key.region]);
        }
        if (LocksReads()) {
            for (const auto& key : txn.read_keys) {
                t_commit = std::max(t_commit, last_t_commit_by_region_[key.region]);
            }
        }
        return t_commit;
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

#pragma once

#include <algorithm>
#include <cstdint>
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
    /// the promise that follows it, to reach every region's storage through the Journal.
    static constexpr double kTCommitFutureDeltaWRTTMultiplier = 1.0;
    const double kTCommitFutureDelta{50.0};

    // access_data[table_name][region_id][key_id] -> AccessDataOfKey
    std::map<std::string, std::vector<std::vector<AccessDataOfKey>>> access_data;

    explicit AdjudicatorSystem(const Workload& wl)
        : kTCommitFutureDelta(kTCommitFutureDeltaWRTTMultiplier * wl.kWRTTMs),
          clock_(wl.clock),
          num_regions_(wl.db.kNumRegions) {
        init_access_data(wl.db);
    }

    /**
     * @brief How long reads at @p read_timestamp_ms, issued at @p now_ms, wait for storage to be
     *        complete up to it (PR_dsql_clocks.md §3.1).
     *
     * Storage serves the read once every region's journal has promised past it. The promise it
     * holds from region a was issued Delta ago, and reads latest_a(now - Delta) + Delta.
     */
    double ReadStallMs(double read_timestamp_ms, double now_ms) const {
        // T_read - (latest_a(now - Delta) + Delta), written as leads over true time so a perfect
        // clock stalls exactly 0.
        const double read_ahead_ms = read_timestamp_ms - now_ms;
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

    bool AttemptCommit(const Transaction& txn, double T_now) {
        double t_commit = T_now + kTCommitFutureDelta;
        for (const auto& key : txn.write_keys) {
            const auto& access = GetAccessDataOfKey(key);
            if (access.last_commit_timestamp_ > txn.start_timestamp) {
                return false;
            }
        }
        for (const auto& key : txn.write_keys) {
            auto& access = GetAccessDataOfKey(key);
            access.last_commit_timestamp_ = t_commit;
        }
        return true;
    }
};

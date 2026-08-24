#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "AccessDataOfKey.h"
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "Transaction.h"
#include "Workload.h"

class AdjudicatorSystem {
public:
    double kTCommitFutureDelta{50.0};

    // access_data[table_name][region_id][key_id] -> AccessDataOfKey
    std::map<std::string, std::vector<std::vector<AccessDataOfKey>>> access_data;

    AdjudicatorSystem() = default;

    explicit AdjudicatorSystem(const Database& db, double commit_future_delta = 50.0)
        : kTCommitFutureDelta(commit_future_delta) {
        init_access_data(db);
    }

    explicit AdjudicatorSystem(const Workload& wl)
        : kTCommitFutureDelta(0.5 * wl.kWRTTMs) {
        init_access_data(wl.db);
    }

private:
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

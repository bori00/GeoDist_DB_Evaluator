#pragma once

#include <cstdint>
#include <map>
#include <queue>
#include <stdexcept>
#include <string>
#include <vector>
#include "Database.h"
#include "Key.h"

using TxnId = uint64_t;

class LockingSystem {
public:
    // waiting_queues[table_name][region_id][key_id]
    std::map<std::string, std::vector<std::vector<std::queue<TxnId>>>> waiting_queues;

    explicit LockingSystem(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            waiting_queues[table_name] = std::vector<std::vector<std::queue<TxnId>>>(
                db.kNumRegions,
                std::vector<std::queue<TxnId>>(table.kNumKeysPerRegion)
            );
        }
    }

    bool RequestLock(TxnId txn_id, const Key& key) {
        auto table_it = waiting_queues.find(key.table_name);
        if (table_it == waiting_queues.end()) {
            throw std::out_of_range("Table '" + key.table_name + "' not found in LockingSystem");
        }
        if (key.region >= table_it->second.size()) {
            throw std::out_of_range("Region " + std::to_string(key.region) + " out of bounds");
        }
        if (key.key_id >= table_it->second[key.region].size()) {
            throw std::out_of_range("Key ID " + std::to_string(key.key_id) + " out of bounds");
        }

        auto& q = table_it->second[key.region][key.key_id];
        bool lock_granted = q.empty();
        q.push(txn_id);
        return lock_granted;
    }
};

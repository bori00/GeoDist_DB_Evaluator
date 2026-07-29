#pragma once

#include <cstdint>
#include <map>
#include <queue>
#include <string>
#include <vector>
#include "Database.h"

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
};

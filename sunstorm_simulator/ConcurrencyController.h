#pragma once

#include <memory>
#include <unordered_map>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "LockData.h"
#include "Transaction.h"

class ConcurrencyController {
public:
    std::unordered_map<Key, LockData> lock_table;

    ConcurrencyController() = default;

    explicit ConcurrencyController(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            for (uint32_t r = 0; r < db.kNumRegions; ++r) {
                for (uint32_t id = 0; id < table.kNumKeysPerRegion; ++id) {
                    Key k{table_name, r, id};
                    lock_table[k] = LockData{};
                }
            }
        }
    }

    void releaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;
    }
};

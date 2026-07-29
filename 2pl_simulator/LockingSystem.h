#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <queue>
#include <stdexcept>
#include <string>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "Transaction.h"

class LockingSystem {
public:
    // waiting_queues[table_name][region_id][key_id]
    std::map<std::string, std::vector<std::vector<std::queue<std::shared_ptr<Transaction>>>>> waiting_queues;

    explicit LockingSystem(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            waiting_queues[table_name] = std::vector<std::vector<std::queue<std::shared_ptr<Transaction>>>>(
                db.kNumRegions,
                std::vector<std::queue<std::shared_ptr<Transaction>>>(table.kNumKeysPerRegion)
            );
        }
    }

    bool RequestLock(std::shared_ptr<Transaction> txn, const Key& key) {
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
        q.push(txn);
        return lock_granted;
    }

    void ReleaseLocks(const Transaction& txn) {
        auto process_keys = [&](auto&& action) {
            for (const auto& key : txn.read_keys) action(key);
            for (const auto& key : txn.write_keys) action(key);
        };

        // Pass 1: Verify transaction is at the head of the queue for all keys
        process_keys([&](const Key& key) {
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

            const auto& q = table_it->second[key.region][key.key_id];
            if (q.empty() || q.front()->txn_id != txn.txn_id) {
                throw std::runtime_error("Transaction " + std::to_string(txn.txn_id) +
                                         " is not at the head of the queue for table '" +
                                         key.table_name + "', region " + std::to_string(key.region) +
                                         ", key " + std::to_string(key.key_id));
            }
        });

        // Pass 2: Remove transaction from the head of each queue
        process_keys([&](const Key& key) {
            auto& q = waiting_queues[key.table_name][key.region][key.key_id];
            q.pop();
        });
    }

    void ReleaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (txn) {
            ReleaseLocks(*txn);
        }
    }
};

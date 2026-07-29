#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "LocksOfKey.h"
#include "Transaction.h"

class LockingSystem {
public:
    // locks[table_name][region_id][key_id] -> LocksOfKey
    std::map<std::string, std::vector<std::vector<LocksOfKey>>> locks;

    explicit LockingSystem(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            locks[table_name] = std::vector<std::vector<LocksOfKey>>(
                db.kNumRegions,
                std::vector<LocksOfKey>(table.kNumKeysPerRegion)
            );
        }
    }

    LocksOfKey& GetLocksOfKey(const Key& key) {
        auto table_it = locks.find(key.table_name);
        if (table_it == locks.end()) {
            throw std::out_of_range("Table '" + key.table_name + "' not found in LockingSystem");
        }
        if (key.region >= table_it->second.size()) {
            throw std::out_of_range("Region " + std::to_string(key.region) + " out of bounds");
        }
        if (key.key_id >= table_it->second[key.region].size()) {
            throw std::out_of_range("Key ID " + std::to_string(key.key_id) + " out of bounds");
        }
        return table_it->second[key.region][key.key_id];
    }

    const LocksOfKey& GetLocksOfKey(const Key& key) const {
        auto table_it = locks.find(key.table_name);
        if (table_it == locks.end()) {
            throw std::out_of_range("Table '" + key.table_name + "' not found in LockingSystem");
        }
        if (key.region >= table_it->second.size()) {
            throw std::out_of_range("Region " + std::to_string(key.region) + " out of bounds");
        }
        if (key.key_id >= table_it->second[key.region].size()) {
            throw std::out_of_range("Key ID " + std::to_string(key.key_id) + " out of bounds");
        }
        return table_it->second[key.region][key.key_id];
    }

    LockState GetLockState(const Key& key) const {
        return GetLocksOfKey(key).state;
    }

    bool RequestLock(std::shared_ptr<Transaction> txn, const Key& key, bool is_write) {
        auto& lock_of_key = GetLocksOfKey(key);

        if (is_write) {
            bool lock_granted = (lock_of_key.state == LockState::None);
            if (lock_granted) {
                lock_of_key.state = LockState::Write;
            }
            lock_of_key.waiting_for_write_queue.push(txn);
            return lock_granted;
        } else {
            bool lock_granted = (lock_of_key.state != LockState::Write);
            if (lock_granted) {
                lock_of_key.state = LockState::Read;
            }
            lock_of_key.waiting_for_read_set.insert(txn);
            return lock_granted;
        }
    }

    void ReleaseLocks(const Transaction& txn) {
        // Pass 1: Verify write locks
        for (const auto& key : txn.write_keys) {
            const auto& lock_of_key = GetLocksOfKey(key);
            if (lock_of_key.waiting_for_write_queue.empty() ||
                lock_of_key.waiting_for_write_queue.front()->txn_id != txn.txn_id) {
                throw std::runtime_error("Transaction " + std::to_string(txn.txn_id) +
                                         " is not at the head of the write queue for table '" +
                                         key.table_name + "', region " + std::to_string(key.region) +
                                         ", key " + std::to_string(key.key_id));
            }
        }

        // Pass 2: Release read locks
        for (const auto& key : txn.read_keys) {
            auto& lock_of_key = GetLocksOfKey(key);
            std::erase_if(lock_of_key.waiting_for_read_set, [&](const auto& ptr) {
                return ptr->txn_id == txn.txn_id;
            });

            if (lock_of_key.waiting_for_read_set.empty()) {
                if (!lock_of_key.waiting_for_write_queue.empty()) {
                    lock_of_key.state = LockState::Write;
                } else {
                    lock_of_key.state = LockState::None;
                }
            } else {
                lock_of_key.state = LockState::Read;
            }
        }

        // Pass 2 (cont): Release write locks
        for (const auto& key : txn.write_keys) {
            auto& lock_of_key = GetLocksOfKey(key);
            lock_of_key.waiting_for_write_queue.pop();

            if (!lock_of_key.waiting_for_read_set.empty()) {
                lock_of_key.state = LockState::Read;
            } else if (!lock_of_key.waiting_for_write_queue.empty()) {
                lock_of_key.state = LockState::Write;
            } else {
                lock_of_key.state = LockState::None;
            }
        }
    }

    void ReleaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (txn) {
            ReleaseLocks(*txn);
        }
    }
};

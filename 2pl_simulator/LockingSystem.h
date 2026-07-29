#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "LocksOfKey.h"
#include "Transaction.h"

struct KeyCompare {
    bool operator()(const Key& a, const Key& b) const {
        if (a.table_name != b.table_name) return a.table_name < b.table_name;
        if (a.region != b.region) return a.region < b.region;
        return a.key_id < b.key_id;
    }
};

using GrantedTxnsResult = std::pair<std::vector<std::shared_ptr<Transaction>>, std::vector<std::shared_ptr<Transaction>>>;

class LockingSystem {
public:
    // locks[table_name][region_id][key_id] -> LocksOfKey
    std::map<std::string, std::vector<std::vector<LocksOfKey>>> locks;

    // Keys where updates have happened and new locks could be granted
    std::set<Key, KeyCompare> updated_keys;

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

    GrantedTxnsResult GrantLocksIfPossible(const Key& key) {
        std::vector<std::shared_ptr<Transaction>> read_ready_txns;
        std::vector<std::shared_ptr<Transaction>> write_ready_txns;

        auto& lock_of_key = GetLocksOfKey(key);

        if (lock_of_key.state == LockState::None) {
            if (!lock_of_key.waiting_for_write_queue.empty()) {
                lock_of_key.state = LockState::Write;
                auto writer = lock_of_key.waiting_for_write_queue.front();
                if (writer->write_keys_to_acquire_count_ <= 0) {
                    throw std::runtime_error("Transaction " + std::to_string(writer->txn_id) +
                                             " write_keys_to_acquire_count_ is <= 0 (" +
                                             std::to_string(writer->write_keys_to_acquire_count_) +
                                             ") when granting write lock on table '" + key.table_name + "'");
                }
                --writer->write_keys_to_acquire_count_;
                if (writer->write_keys_to_acquire_count_ == 0) {
                    write_ready_txns.push_back(writer);
                }
            } else if (!lock_of_key.waiting_for_read_set.empty()) {
                lock_of_key.state = LockState::Read;
                for (const auto& reader_txn : lock_of_key.waiting_for_read_set) {
                    if (reader_txn->read_keys_to_acquire_count_ <= 0) {
                        throw std::runtime_error("Transaction " + std::to_string(reader_txn->txn_id) +
                                                 " read_keys_to_acquire_count_ is <= 0 (" +
                                                 std::to_string(reader_txn->read_keys_to_acquire_count_) +
                                                 ") when granting read lock on table '" + key.table_name + "'");
                    }
                    --reader_txn->read_keys_to_acquire_count_;
                    if (reader_txn->read_keys_to_acquire_count_ == 0) {
                        read_ready_txns.push_back(reader_txn);
                    }
                }
            }
        }

        return {read_ready_txns, write_ready_txns};
    }

    GrantedTxnsResult RequestLock(std::shared_ptr<Transaction> txn, const Key& key, bool is_write) {
        auto& lock_of_key = GetLocksOfKey(key);

        if (is_write) {
            lock_of_key.waiting_for_write_queue.push(txn);
        } else {
            lock_of_key.waiting_for_read_set.insert(txn);
        }

        updated_keys.insert(key);
        return GrantLocksIfPossible(key);
    }

    GrantedTxnsResult GrantLocksWherePossibleUpdatedKeys() {
        std::vector<std::shared_ptr<Transaction>> all_read_ready;
        std::vector<std::shared_ptr<Transaction>> all_write_ready;

        auto keys_to_process = std::move(updated_keys);
        updated_keys.clear();

        for (const auto& key : keys_to_process) {
            auto [read_ready, write_ready] = GrantLocksIfPossible(key);
            all_read_ready.insert(all_read_ready.end(), read_ready.begin(), read_ready.end());
            all_write_ready.insert(all_write_ready.end(), write_ready.begin(), write_ready.end());
        }

        return {all_read_ready, all_write_ready};
    }

    GrantedTxnsResult ReleaseLocks(const Transaction& txn) {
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
                lock_of_key.state = LockState::None;
            }
            updated_keys.insert(key);
        }

        // Pass 2 (cont): Release write locks
        for (const auto& key : txn.write_keys) {
            auto& lock_of_key = GetLocksOfKey(key);
            lock_of_key.waiting_for_write_queue.pop();
            lock_of_key.state = LockState::None;
            updated_keys.insert(key);
        }

        return GrantLocksWherePossibleUpdatedKeys();
    }

    GrantedTxnsResult ReleaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (txn) {
            return ReleaseLocks(*txn);
        }
        return {};
    }
};

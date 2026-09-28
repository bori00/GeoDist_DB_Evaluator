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
#include <assert.h>
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "simulations/core/lock/WaitingQueueStats.h"
#include "LocksOfKey.h"
#include "Transaction.h"

struct KeyCompare {
    bool operator()(const Key& a, const Key& b) const {
        if (a.table_name != b.table_name) return a.table_name < b.table_name;
        if (a.region != b.region) return a.region < b.region;
        return a.key_id < b.key_id;
    }
};

struct LockGrantResult {
    std::vector<std::shared_ptr<Transaction>> read_ready_txns;
    std::vector<std::shared_ptr<Transaction>> write_ready_txns;
    std::vector<std::shared_ptr<Transaction>> aborted_txns;
};

class LockingSystem {
public:
    // locks[table_name][region_id][key_id] -> LocksOfKey
    std::map<std::string, std::vector<std::vector<LocksOfKey>>> locks;

    // Keys where updates have happened and new locks could be granted
    std::set<Key, KeyCompare> updated_keys;

    explicit LockingSystem(const Database& db, bool allow_wound_after_prepare = false)
        : allow_wound_after_prepare_(allow_wound_after_prepare) {
        for (const auto& [table_name, table] : db.kTables) {
            locks[table_name] = std::vector<std::vector<LocksOfKey>>(
                db.kNumRegions,
                std::vector<LocksOfKey>(table.kNumKeysPerRegion)
            );
            total_locks_ += static_cast<size_t>(db.kNumRegions) * table.kNumKeysPerRegion;
        }
    }

    /// Every lock the database declares, contended or not.
    size_t TotalLockCount() const { return total_locks_; }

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

    /**
     * @brief Histogram of lock queue depth: entry `i` counts the locks holding exactly `i` waiters.
     *
     * Covers every lock in the database, so entry 0 is the uncontended majority and the sum is
     * TotalLockCount(). A histogram rather than one entry per lock because the two are the same
     * information and this one is a handful of numbers instead of millions.
     *
     * Deliberately unprocessed: summarising belongs to sim_core::WaitingQueueStats, so the same
     * percentile convention serves both simulators and this stays a lock system.
     *
     * The depth counted is the queue's own size. Aborted transactions are popped lazily, so a
     * queue can briefly include entries whose transaction is already gone -- the measurement is
     * the depth of the structure the simulator maintains, not a filtered view of it.
     *
     * Only the non-empty queues are visited: the map holds one LocksOfKey per declared key, which
     * runs to millions on the larger workloads, so a full scan every 100 ms would cost more than
     * the simulation itself. `keys_with_waiters_` is the working set -- appended to whenever a
     * request is queued, and pruned here once a key drains, which keeps it honest without any
     * bookkeeping on the several paths that pop. Entry 0 is then whatever is left over.
     *
     * Read-only as far as the simulation is concerned: it touches no generator and mutates
     * nothing a transaction can observe, so sampling cannot change a run's results.
     */
    std::vector<size_t> GetWaitingQueueDepthHistogram() const {
        std::vector<size_t> histogram(1, 0);
        size_t contended = 0;
        for (auto it = keys_with_waiters_.begin(); it != keys_with_waiters_.end();) {
            const size_t depth = GetLocksOfKey(*it).waiting_queue.size();
            if (depth == 0) {
                it = keys_with_waiters_.erase(it);
                continue;
            }
            if (depth >= histogram.size()) histogram.resize(depth + 1, 0);
            ++histogram[depth];
            ++contended;
            ++it;
        }
        histogram[0] = total_locks_ - contended;
        return histogram;
    }

    LockGrantResult GrantLocksIfPossible(const Key& key) {
        std::vector<std::shared_ptr<Transaction>> read_ready_txns;
        std::vector<std::shared_ptr<Transaction>> write_ready_txns;
        std::vector<std::shared_ptr<Transaction>> aborted_txns;

        auto& lock_of_key = GetLocksOfKey(key);

        // Pop all aborted transactions from top of waiting_queue
        while (!lock_of_key.waiting_queue.empty() && lock_of_key.waiting_queue.top().txn->is_aborted) {
            lock_of_key.waiting_queue.pop();
        }

        if (!lock_of_key.waiting_queue.empty()) {
            const auto& top_req = lock_of_key.waiting_queue.top();

            if (lock_of_key.state == LockState::None && top_req.type == LockAccessType::Write) {
                lock_of_key.state = LockState::Write;
                auto writer = top_req.txn;
                lock_of_key.current_writer = writer;
                lock_of_key.waiting_queue.pop();

                if (writer->write_keys_to_acquire_count_ <= 0) {
                    throw std::runtime_error("Transaction " + std::to_string(writer->txn_id) +
                                             " write_keys_to_acquire_count_ is <= 0 (" +
                                             std::to_string(writer->write_keys_to_acquire_count_) +
                                             ") when granting write lock on table '" + key.table_name + "'");
                }
                --writer->write_keys_to_acquire_count_;
                --writer->write_keys_to_acquire_per_region_[key.region];
                if (writer->write_keys_to_acquire_count_ == 0) {
                    write_ready_txns.push_back(writer);
                }
            } else if (lock_of_key.state == LockState::None || lock_of_key.state == LockState::Read) {
                lock_of_key.state = LockState::Read;
                while (!lock_of_key.waiting_queue.empty()) {
                    if (lock_of_key.waiting_queue.top().txn->is_aborted) {
                        lock_of_key.waiting_queue.pop();
                        continue;
                    }

                    if (lock_of_key.waiting_queue.top().type != LockAccessType::Read) {
                        break;
                    }

                    auto reader_txn = lock_of_key.waiting_queue.top().txn;
                    lock_of_key.waiting_queue.pop();
                    lock_of_key.current_readers.insert(reader_txn);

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

        return {read_ready_txns, write_ready_txns, aborted_txns};
    }

    LockGrantResult RequestLock(std::shared_ptr<Transaction> txn, const Key& key, bool is_write) {
        auto& lock_of_key = GetLocksOfKey(key);
        std::vector<std::shared_ptr<Transaction>> aborted_txns;
        if (is_write) txn->write_phase_started_ = true;

        // If requesting a write lock and txn currently holds a read lock on this key, drop the read lock first
        if (is_write && lock_of_key.state == LockState::Read) {
            lock_of_key.current_readers.erase(txn);
            if (lock_of_key.current_readers.empty()) {
                lock_of_key.state = LockState::None;
            }
        }

        // Wound-wait: an older transaction aborts the younger holders it actually conflicts
        // with. A write request conflicts with everything; a read request only with a write
        // lock, since read locks are shared -- a reader arriving at a key other readers hold is
        // granted alongside them, so there is nothing to wound.
        if (lock_of_key.state == LockState::Write) {
            if (lock_of_key.current_writer && lock_of_key.current_writer->txn_id != txn->txn_id &&
                lock_of_key.current_writer->start_timestamp > txn->start_timestamp &&
                IsWoundable(*lock_of_key.current_writer, key)) {
                auto aborted = lock_of_key.current_writer;
                aborted->is_aborted = true;
                aborted_txns.push_back(aborted);
                ReleaseLocksInternal(*aborted);
            }
        } else if (is_write && lock_of_key.state == LockState::Read) {
            std::vector<std::shared_ptr<Transaction>> readers_to_abort;
            for (const auto& reader : lock_of_key.current_readers) {
                if (reader->txn_id != txn->txn_id && reader->start_timestamp > txn->start_timestamp &&
                    IsWoundable(*reader, key)) {
                    readers_to_abort.push_back(reader);
                }
            }
            for (const auto& aborted : readers_to_abort) {
                aborted->is_aborted = true;
                aborted_txns.push_back(aborted);
                ReleaseLocksInternal(*aborted);
            }
        }

        // After the aborts, place the new txn in the PQ
        if (is_write) {
            lock_of_key.waiting_queue.push(LockRequest{txn, LockAccessType::Write});
        } else {
            lock_of_key.waiting_queue.push(LockRequest{txn, LockAccessType::Read});
        }
        updated_keys.insert(key);
        // Working set for SampleWaitingQueues; entries are pruned there once the queue drains,
        // so nothing has to be removed on the several paths that pop.
        keys_with_waiters_.insert(key);

        auto grant_res = GrantLocksWherePossibleUpdatedKeys();
        grant_res.aborted_txns.insert(grant_res.aborted_txns.end(), aborted_txns.begin(), aborted_txns.end());
        return grant_res;
    }

    LockGrantResult GrantLocksWherePossibleUpdatedKeys() {
        std::vector<std::shared_ptr<Transaction>> all_read_ready;
        std::vector<std::shared_ptr<Transaction>> all_write_ready;
        std::vector<std::shared_ptr<Transaction>> all_aborted;

        auto keys_to_process = std::move(updated_keys);
        updated_keys.clear();

        for (const auto& key : keys_to_process) {
            auto result = GrantLocksIfPossible(key);
            all_read_ready.insert(all_read_ready.end(), result.read_ready_txns.begin(), result.read_ready_txns.end());
            all_write_ready.insert(all_write_ready.end(), result.write_ready_txns.begin(), result.write_ready_txns.end());
            all_aborted.insert(all_aborted.end(), result.aborted_txns.begin(), result.aborted_txns.end());
        }

        return {all_read_ready, all_write_ready, all_aborted};
    }

    LockGrantResult ReleaseLocks(const Transaction& txn) {
        ReleaseLocksInternal(txn);
        return GrantLocksWherePossibleUpdatedKeys();
    }

    LockGrantResult ReleaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (txn) {
            return ReleaseLocks(*txn);
        }
        return {};
    }

private:
    /// Keys that have had a waiter queued at some point and may still have one. A superset of the
    /// truly contended keys, trimmed lazily by SampleWaitingQueues. Mutable because sampling is
    /// logically a read.
    mutable std::set<Key, KeyCompare> keys_with_waiters_;

    size_t total_locks_{0};
    bool allow_wound_after_prepare_{false};

    /// A prepared participant cannot be wounded. The home region hosts the coordinator, which
    /// skips prepare, so keys there stay woundable.
    bool IsWoundable(const Transaction& holder, const Key& key) const {
        if (allow_wound_after_prepare_ || key.region == holder.home_region_id) return true;
        return !holder.IsPreparedIn(key.region);
    }

    void ReleaseLocksInternal(const Transaction& txn) {
        // Pass 1: Release read locks
        for (const auto& key : txn.read_keys) {
            auto& lock_of_key = GetLocksOfKey(key);
            std::erase_if(lock_of_key.current_readers, [&](const auto& ptr) {
                return ptr->txn_id == txn.txn_id;
            });
            if (lock_of_key.current_readers.empty() && lock_of_key.state == LockState::Read) {
                lock_of_key.state = LockState::None;
            }
            updated_keys.insert(key);
        }

        // Pass 2: Release write locks
        for (const auto& key : txn.write_keys) {
            auto& lock_of_key = GetLocksOfKey(key);
            if (lock_of_key.current_writer && lock_of_key.current_writer->txn_id == txn.txn_id) {
                lock_of_key.current_writer = nullptr;
                lock_of_key.state = LockState::None;
            }
            updated_keys.insert(key);
        }
    }
};

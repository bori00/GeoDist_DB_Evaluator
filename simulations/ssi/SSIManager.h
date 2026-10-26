#pragma once

#include <algorithm>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>
#include "Database.h"
#include "simulations/core/workload/Key.h"
#include "LockData.h"
#include "Transaction.h"

class SSIManager {
public:
    std::unordered_map<Key, LockData> lock_table;

    SSIManager() = default;

    explicit SSIManager(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            for (uint32_t r = 0; r < db.kNumRegions; ++r) {
                for (uint32_t id = 0; id < table.kNumKeysPerRegion; ++id) {
                    Key k{table_name, r, id};
                    lock_table[k] = LockData{};
                }
            }
        }
    }

    /// Aborts @p txn: marks it ABORTED and drops its conflicts and locks. The caller schedules its retry.
    void AbortTxn(const std::shared_ptr<Transaction>& txn) {
        txn->status = TxnStatus::ABORTED;
        txn->is_aborted = true;
        txn->in_RW_conflicts.clear();
        releaseLocksOnAbort(txn);
    }

    /// On abort: the txn's reads and writes stop mattering at once.
    void releaseLocksOnAbort(const std::shared_ptr<Transaction>& txn) {
        for (const auto& key : txn->read_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.RemoveActiveReaderOnAbort(txn);
            }
        }
        for (const auto& key : txn->write_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.writers.erase(txn);
            }
        }
    }

    /// On commit: the txn's reads keep their SIREAD locks (PR_Siread.md); its writes are released.
    void releaseLocksOnCommit(const std::shared_ptr<Transaction>& txn) {
        committed_txns_.push_back(txn);
        for (const auto& key : txn->read_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.MoveReaderToCommitted(txn);
            }
        }
        for (const auto& key : txn->write_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.writers.erase(txn);
            }
        }
    }

    /// Drops the SIREAD locks of every txn with T_commit <= @p t_ms: no txn that is active, or
    /// will start, overlaps it (PR_Siread.md, step 6). Costs only what it drops.
    void CleanupSireadLocks(double t_ms) {
        while (!committed_txns_.empty() && committed_txns_.front()->TCommitMs() <= t_ms) {
            const auto& txn = committed_txns_.front();
            for (const auto& key : txn->read_keys) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) it->second.DropSireadLocksCommittedBy(txn->TCommitMs());
            }
            committed_txns_.pop_front();
        }
    }

    /// Registers txn's reads. Aborts txn on an edge txn -> writer whose writer already has an
    /// rw-antidependency to a committed txn.
    void readRequest(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        txn->t_start_ms = t_now_ms;

        for (const auto& key : txn->read_keys) {
            auto& lock_data = lock_table[key];

            lock_data.AddActiveReader(txn);

            size_t total_writers = lock_data.writers.size();
            size_t inactive_writers = 0;

            for (const auto& writer : lock_data.writers) {
                bool is_active_or_prepared = (writer->status == TxnStatus::ACTIVE || writer->status == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_writers++;
                } else if (writer != txn) {
                    writer->in_RW_conflicts.insert(txn);
                    if (CompletesDangerousStructureWithCommittedT3(*txn, *writer)) {
                        AbortTxn(txn);
                        return;
                    }
                }
            }

            if (total_writers > 0 && (static_cast<double>(inactive_writers) / static_cast<double>(total_writers)) > 0.20) {
                lock_data.cleanupWriters();
            }
        }
    }

    /// Registers txn's writes. Aborts txn on an edge reader -> txn if txn already has an
    /// rw-antidependency to a committed txn, unless the reader committed strictly before it.
    void writeRequest(const std::shared_ptr<Transaction>& txn) {
        for (const auto& key : txn->write_keys) {
            auto& lock_data = lock_table[key];

            lock_data.writers.insert(txn);

            size_t total_readers = lock_data.NumActiveReaders();
            size_t inactive_readers = 0;

            // Readers that overlapped txn, committed ones included: their SIREAD locks outlive them.
            for (const auto& reader : lock_data.GetConcurrentReaders(txn->TStartMs())) {
                bool is_concurrent = (reader->status == TxnStatus::ACTIVE || reader->status == TxnStatus::PREPARED ||
                                      reader->status == TxnStatus::COMMITTED);
                if (!is_concurrent) {
                    inactive_readers++;
                } else if (reader != txn) {
                    txn->in_RW_conflicts.insert(reader);
                    if (CompletesDangerousStructureWithCommittedT3(*reader, *txn)) {
                        AbortTxn(txn);
                        return;
                    }
                }
            }

            if (total_readers > 0 && (static_cast<double>(inactive_readers) / static_cast<double>(total_readers)) > 0.20) {
                lock_data.cleanupReaders();
            }
        }
    }

    /// First-committer-wins: a writer of one of txn's keys committed after txn's snapshot.
    bool HasLostWriteRace(const std::shared_ptr<Transaction>& txn) const {
        for (const auto& key : txn->write_keys) {
            auto it = lock_table.find(key);
            if (it == lock_table.end()) continue;
            if (it->second.last_write_timestamp > txn->TStartMs()) return true;
        }
        return false;
    }

    /// Takes the waiters of @p writer's keys, in queue order, once it has committed. Each is no
    /// longer waiting; the caller validates it again. Aborted waiters are dropped. All are woken:
    /// every one of them has lost to the committed writer.
    std::vector<std::shared_ptr<Transaction>> TakeWaitersOfCommittedWriter(const std::shared_ptr<Transaction>& writer) {
        std::vector<std::shared_ptr<Transaction>> woken;
        for (const auto& key : writer->write_keys) {
            auto it = lock_table.find(key);
            if (it == lock_table.end()) continue;
            for (const auto& waiter : it->second.waiters) {
                if (waiter->waiting_for_writers && waiter->status == TxnStatus::ACTIVE) {
                    waiter->waiting_for_writers = false;
                    woken.push_back(waiter);
                }
            }
            it->second.waiters.clear();
        }
        return woken;
    }

    /**
     * @brief Validates txn against its rw-antidependencies and applies aborts.
     *
     * Evaluate-then-apply, in two phases, so the result does not depend on the
     * order in which in_RW_conflicts is traversed. Previously the scan aborted
     * victims as it went and short-circuited on the first PREPARED conflict,
     * which made both the victim set and the outcome depend on hash order --
     * i.e. on heap addresses, and so on the process. Phase 1 only reads status,
     * phase 2 only writes, so traversal order is no longer observable.
     *
     * @param commit_time_ms When txn's writes become durable, i.e. their CSN.
     * @return The transactions aborted, ordered deterministically.
     */
    std::vector<std::shared_ptr<Transaction>> commitRequest(const std::shared_ptr<Transaction>& txn,
                                                            double commit_time_ms) {
        std::vector<std::shared_ptr<Transaction>> aborted_txns;
        if (txn->status == TxnStatus::ABORTED) {
            txn->is_aborted = true;
            return aborted_txns;
        }

        // Ahead of the rw check, as in PostgreSQL: the write race is decided at
        // the UPDATE, before the serialization check at commit. Losing it aborts
        // txn alone, which resolves the structures txn was in, so no victim of
        // the rw check is touched. A PREPARED holder is waited for first.
        if (WaitForPreparedWriters(txn)) {
            return aborted_txns;
        }
        if (HasLostWriteRace(txn)) {
            AbortTxn(txn);
            aborted_txns.push_back(txn);
            return aborted_txns;
        }

        // Phase 1 -- evaluate against the unmodified status snapshot.
        std::vector<std::shared_ptr<Transaction>> victims;
        bool prepared_conflict = false;
        for (const auto& b : txn->in_RW_conflicts) {
            if (b->status == TxnStatus::ABORTED || b->status == TxnStatus::COMMITTED) continue;

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts) {
                if (a != b && a->status != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }
            if (!chain_found) continue;

            // A PREPARED conflict cannot be aborted, so txn aborts itself instead.
            if (b->status == TxnStatus::PREPARED) {
                prepared_conflict = true;
            } else {
                victims.push_back(b);
            }
        }

        // Phase 2 -- apply. Every decision was made in phase 1, so applying one
        // abort cannot change whether another still qualifies.
        //
        // If txn aborts itself, stop there: that resolves the dangerous
        // structures txn participated in, so the other victims are left alone.
        if (prepared_conflict) {
            AbortTxn(txn);
            aborted_txns.push_back(txn);
            return aborted_txns;
        }

        // Only the victims are sorted, never the full conflict set: this list is
        // short, and its order is observable downstream because retries are
        // enqueued with equal timestamps into a non-stable priority queue.
        std::sort(victims.begin(), victims.end(), AttemptLess{});

        for (const auto& b : victims) {
            AbortTxn(b);
            aborted_txns.push_back(b);
        }

        // Stamped here rather than once durable: PREPARED is never aborted, so the
        // outcome is already settled, and a transaction whose snapshot falls in
        // between must still see the real commit time.
        for (const auto& key : txn->write_keys) {
            lock_table[key].last_write_timestamp = commit_time_ms;
        }

        FlagReadersOfPreparedWriter(txn, commit_time_ms);
        txn->status = TxnStatus::PREPARED;
        txn->is_aborted = false;
        return aborted_txns;
    }

private:
    /**
     * @brief Queues txn behind every PREPARED writer of its keys, as PostgreSQL's row lock does.
     *
     * In SSI a PREPARED txn never aborts: all it has left is its durable write. So txn has lost
     * the race either way; it waits for the commit and is then validated again, which aborts it
     * once instead of on every retry.
     *
     * @return Whether txn is waiting.
     */
    bool WaitForPreparedWriters(const std::shared_ptr<Transaction>& txn) {
        bool blocked = false;
        for (const auto& key : txn->write_keys) {
            auto& lock_data = lock_table[key];
            bool key_blocked = false;
            for (const auto& w : lock_data.writers) {
                if (w != txn && w->status == TxnStatus::PREPARED) {
                    key_blocked = true;
                    break;
                }
            }
            if (!key_blocked) continue;
            blocked = true;
            // May duplicate a stale entry from an earlier wait; TakeWaitersOfCommittedWriter wakes txn once.
            lock_data.waiters.push_back(txn);
        }
        txn->waiting_for_writers = blocked;
        return blocked;
    }

    /// On prepare of @p writer, which then commits at @p t_commit_ms for sure: records that
    /// T_commit on its live readers. An edge reader -> writer registered from now on escapes
    /// the writer's own check, which has just run.
    void FlagReadersOfPreparedWriter(const std::shared_ptr<Transaction>& writer, double t_commit_ms) {
        for (const auto& reader : writer->in_RW_conflicts) {
            if (reader->status == TxnStatus::ACTIVE || reader->status == TxnStatus::PREPARED) {
                auto& earliest = reader->earliest_out_conflict_commit_ms;
                earliest = earliest ? std::min(*earliest, t_commit_ms) : t_commit_ms;
            }
        }
    }

    /// Whether the new edge @p t1 -> @p t2 completes a dangerous structure t1 -> t2 -> T3 whose
    /// T3 commits first: t2 has an out-conflict to a prepared or committed T3, and t1 has not
    /// committed strictly before T3's T_commit. A T_commit tie counts as dangerous.
    static bool CompletesDangerousStructureWithCommittedT3(const Transaction& t1, const Transaction& t2) {
        if (!t2.earliest_out_conflict_commit_ms) return false;
        return t1.status != TxnStatus::COMMITTED || *t2.earliest_out_conflict_commit_ms <= t1.TCommitMs();
    }

    /// Committed txns whose SIREAD locks are still held, in T_commit order.
    std::deque<std::shared_ptr<Transaction>> committed_txns_;
};

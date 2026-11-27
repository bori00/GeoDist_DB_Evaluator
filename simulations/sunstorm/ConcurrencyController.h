#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "LockData.h"
#include "Transaction.h"

/// Outcome of the write check in one region.
enum class WriteCheck { kOk, kLost, kBlocked };

class ConcurrencyController {
public:
    uint32_t num_regions{0};
    double kWRTTMs{0.0};
    /// Keep each key's PREPARED writers, for the snapshot stall (Sunstorm_MRR_Opt_Plan.md).
    bool track_prepared_writers{false};
    std::unordered_map<Key, LockData> lock_table;

    ConcurrencyController() = default;

    explicit ConcurrencyController(const Database& db, double wrtt_ms = 0.0,
                                   bool track_prepared = false)
        : num_regions(db.kNumRegions), kWRTTMs(wrtt_ms), track_prepared_writers(track_prepared) {
        for (const auto& [table_name, table] : db.kTables) {
            for (uint32_t r = 0; r < db.kNumRegions; ++r) {
                for (uint32_t id = 0; id < table.kNumKeysPerRegion; ++id) {
                    Key k{table_name, r, id};
                    lock_table[k] = LockData{};
                }
            }
        }
    }

    AbortMap RequestRead_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        AbortMap aborted_txns_map;
        ReadSnapshot(txn, t_now_ms);
        RegisterReadAttempt(txn, t_now_ms, txn->home_region_id, aborted_txns_map);
        return aborted_txns_map;
    }

    AbortMap RequestWrite_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        AbortMap aborted_txns_map;
        RegisterWriteAttempt(txn, t_now_ms, txn->home_region_id, aborted_txns_map);
        return aborted_txns_map;
    }

    AbortMap RequestCommit_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        AbortMap aborted_txns_map;

        // Ahead of the rw check, as in PostgreSQL: the write race is decided at
        // the UPDATE, before the serialization check at commit. Only the write
        // check applies at home -- no read here was speculative.
        switch (CheckSIWritePerRegion(txn, txn->home_region_id)) {
            case WriteCheck::kLost:
                abortTxnInRegion(txn, aborted_txns_map, txn->home_region_id);
                return aborted_txns_map;
            case WriteCheck::kBlocked:
                // Stays ACTIVE; validated again once the holder commits or aborts.
                QueueBehindPreparedWriters(txn, txn->home_region_id);
                return aborted_txns_map;
            case WriteCheck::kOk:
                break;
        }

        aborted_txns_map = VerifyNoDangerousStructures(txn, txn->home_region_id);
        if (txn->status_known_to_region[txn->home_region_id] == TxnStatus::ABORTED) {
            return aborted_txns_map;
        }

        txn->status_known_to_region[txn->home_region_id] = TxnStatus::PREPARED;
        RecordPrepared(txn, txn->home_region_id, t_now_ms);
        if (!txn->is_multi_region) {
            txn->status = TxnStatus::PREPARED;
        }
        return aborted_txns_map;
    }



    AbortMap RequestCommit_Remote(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        AbortMap aborted_txns_map;

        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r != txn->home_region_id) {
                RequestCommit_RemoteRegion(txn, r, t_now_ms, aborted_txns_map);
            }
        }

        MarkPreparedIfAllRegionsAre(txn);
        return aborted_txns_map;
    }

    /// Validates txn again in remote region @p region_id, after waiting there.
    AbortMap RevalidateRemoteRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id,
                                    double t_now_ms) {
        AbortMap aborted_txns_map;
        RequestCommit_RemoteRegion(txn, region_id, t_now_ms, aborted_txns_map);
        MarkPreparedIfAllRegionsAre(txn);
        return aborted_txns_map;
    }

    void Commit(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        if (txn->status != TxnStatus::PREPARED) {
            throw std::runtime_error("Cannot commit transaction that is not in PREPARED state");
        }

        for (const auto& key : txn->write_keys) {
            lock_table[key].last_write_timestamp = t_now_ms;
        }

        txn->status = TxnStatus::COMMITTED;
        txn->t_commit_ms = t_now_ms;
        for (size_t r = 0; r < txn->status_known_to_region.size(); ++r) {
            txn->status_known_to_region[r] = TxnStatus::COMMITTED;
        }
        FlagReadersOfCommittedWriter(txn);
        releaseLocksOnCommit(txn);
        ReleasePrepared(txn, t_now_ms);
    }

    /// (waiter, region) for keys released since the last call, in release and queue order. The
    /// caller validates each still-waiting one again in that region.
    std::vector<std::pair<std::shared_ptr<Transaction>, uint32_t>> TakeWokenWaiters() {
        return std::exchange(woken_waiters_, {});
    }

    void Abort(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        txn->status = TxnStatus::ABORTED;
        for (size_t r = 0; r < txn->status_known_to_region.size(); ++r) {
            txn->status_known_to_region[r] = TxnStatus::ABORTED;
        }
        UnlinkFromConflictGraph(txn);
        releaseLocksOnAbort(txn);
        // abortTxnInRegion never hits a PREPARED region, so only here can an entry be released.
        ReleasePrepared(txn, t_now_ms);
    }

    /// The writers txn's home region knows to be PREPARED, at @p t_now_ms, on its remote read
    /// keys: those PREPARED there WRTT/2 ago, as the follower replica lags by that much. One
    /// entry per writer.
    std::vector<const PreparedWriter*> KnownPreparedRemoteWriters(const std::shared_ptr<Transaction>& txn,
                                                                  double t_now_ms) {
        std::vector<const PreparedWriter*> blockers;
        // released_at + W/2 is bit-identical to the SnapshotRelease time; now - W/2 may not be, and
        // a reader at that time would then join a writer whose release already fired.
        const double half_wrtt = kWRTTMs / 2.0;
        for (const auto& key : txn->read_keys) {
            if (key.region == txn->home_region_id) continue;
            auto& lock_data = lock_table[key];
            lock_data.PruneKnownEverywhere(t_now_ms, half_wrtt);
            for (const auto& entry : lock_data.prepared_writers) {
                if (entry.txn->txn_id == txn->txn_id) continue;
                if (entry.prepared_at_ms + half_wrtt <= t_now_ms &&
                    (!entry.released_at_ms || *entry.released_at_ms + half_wrtt > t_now_ms) &&
                    std::none_of(blockers.begin(), blockers.end(),
                                 [&](const PreparedWriter* b) { return b->txn == entry.txn; })) {
                    blockers.push_back(&entry);
                }
            }
        }
        return blockers;
    }

    /**
     * Drops the SIREAD locks of every txn with T_commit <= @p t_ms: no txn that is active, or will
     * start, overlaps it (PR_Siread.md, step 6). Costs only what it drops.
     *
     * Also clears the txn's conflict sets, or in-set chains would keep the whole history alive. Its
     * out_RW_conflicts is read only while the txn itself is validated or aborted. Its
     * in_RW_conflicts is read only while it is the pivot of an active txn's check, which needs the
     * two to overlap -- impossible once popped.
     */
    void CleanupSireadLocks(double t_ms) {
        while (!committed_txns_.empty() && committed_txns_.front()->TCommitMs() <= t_ms) {
            const auto& txn = committed_txns_.front();
            for (const auto& key : txn->read_keys) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) it->second.DropSireadLocksCommittedBy(txn->TCommitMs());
            }
            txn->clear_in_RW_conflicts();
            txn->clear_out_RW_conflicts();
            committed_txns_.pop_front();
        }
    }

private:
    /// Records txn as PREPARED on its write keys in @p region_id.
    void RecordPrepared(const std::shared_ptr<Transaction>& txn, uint32_t region_id, double t_now_ms) {
        if (!track_prepared_writers) return;
        txn->prepared_somewhere = true;
        for (const auto& key : txn->write_keys) {
            if (key.region == region_id) lock_table[key].AddPrepared(txn, t_now_ms);
        }
    }

    /// Releases txn's PREPARED entries, everywhere at once. Its snapshot dependents are woken by
    /// the Simulator.
    void ReleasePrepared(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        if (!track_prepared_writers) return;
        for (const auto& key : txn->write_keys) lock_table[key].MarkReleased(txn, t_now_ms);
    }

    /// Whether the new edge @p t1 -> @p t2 in @p region_id completes a dangerous structure
    /// t1 -> t2 -> T3 whose T3 committed first: t2 has an out-conflict there to a committed T3,
    /// and t1 has not committed strictly before it. A T_commit tie counts as dangerous.
    static bool CompletesDangerousStructureWithCommittedT3(const Transaction& t1, const Transaction& t2,
                                                           uint32_t region_id) {
        const auto& t3_commit_ms = t2.earliest_out_conflict_commit_ms[region_id];
        if (!t3_commit_ms) return false;
        return t1.status_known_to_region[region_id] != TxnStatus::COMMITTED || *t3_commit_ms <= t1.TCommitMs();
    }

    /// Committed txns whose SIREAD locks are still held, in T_commit order.
    std::deque<std::shared_ptr<Transaction>> committed_txns_;

    /// On commit of @p writer: records its T_commit, per region, on its readers still ACTIVE or
    /// PREPARED there.
    void FlagReadersOfCommittedWriter(const std::shared_ptr<Transaction>& writer) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            for (const auto& reader : writer->in_RW_conflicts[r]) {
                const TxnStatus status = reader->status_known_to_region[r];
                if (status == TxnStatus::ACTIVE || status == TxnStatus::PREPARED) {
                    auto& earliest = reader->earliest_out_conflict_commit_ms[r];
                    earliest = earliest ? std::min(*earliest, writer->TCommitMs()) : writer->TCommitMs();
                }
            }
        }
    }

    /// Drops @p txn from both sides of every conflict edge it is part of.
    ///
    /// Called only once txn is ABORTED everywhere, and every reader of these
    /// sets skips ABORTED entries, so removing them cannot change an outcome.
    /// What it does change is lifetime: the edges are stored as two mutually
    /// owning shared_ptr sets, so an edge that outlives both endpoints is a
    /// reference cycle that never frees. Clearing only txn's own sets, as this
    /// used to, left the peer's half of every edge behind and leaked the
    /// transaction for the rest of the run.
    void UnlinkFromConflictGraph(const std::shared_ptr<Transaction>& txn) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            for (const auto& peer : txn->in_RW_conflicts[r]) {
                if (peer != txn) peer->out_RW_conflicts[r].erase(txn);
            }
            for (const auto& peer : txn->out_RW_conflicts[r]) {
                if (peer != txn) peer->in_RW_conflicts[r].erase(txn);
            }
        }
        txn->clear_in_RW_conflicts();
        txn->clear_out_RW_conflicts();
    }

    void releaseLocksInRegionOnAbort(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        for (const auto& key : txn->read_keys) {
            if (key.region == region_id) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) {
                    it->second.RemoveActiveReaderOnAbort(txn);
                }
            }
        }
        for (const auto& key : txn->write_keys) {
            if (key.region == region_id) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) {
                    it->second.writers_local.erase(txn);
                    WakeWaiters(it->second, region_id);
                }
            }
        }
    }

    /// On commit, everywhere at once: the txn's reads keep their SIREAD locks (PR_Siread.md); its
    /// writes are released.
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
                it->second.writers_local.erase(txn);
                WakeWaiters(it->second, key.region);
            }
        }
    }

    /// On abort, in every region: the txn's reads and writes stop mattering at once.
    void releaseLocksOnAbort(const std::shared_ptr<Transaction>& txn) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            releaseLocksInRegionOnAbort(txn, r);
        }
    }

    void RequestCommit_RemoteRegion(const std::shared_ptr<Transaction>& txn,
                                   uint32_t region_id,
                                   double t_now_ms,
                                   AbortMap& aborted_txns_map) {
        if (!RegisterReadAttempt(txn, t_now_ms, region_id, aborted_txns_map) ||
            !RegisterWriteAttempt(txn, t_now_ms, region_id, aborted_txns_map)) {
            return;
        }

        if (!VerifyValidAsyncSnapshotPerRegion(txn, region_id)) {
            abortTxnInRegion(txn, aborted_txns_map, region_id);
            return;
        }
        const WriteCheck write_check = CheckSIWritePerRegion(txn, region_id);
        if (write_check == WriteCheck::kBlocked) {
            // Stays ACTIVE here; validated again once the holder commits or aborts.
            QueueBehindPreparedWriters(txn, region_id);
            return;
        }
        if (write_check == WriteCheck::kLost) {
            abortTxnInRegion(txn, aborted_txns_map, region_id);
            return;
        }

        auto remote_aborts = VerifyNoDangerousStructures(txn, region_id);
        for (const auto& [attempt, entry] : remote_aborts) {
            auto& merged = aborted_txns_map[attempt];
            merged.txn = entry.txn;
            merged.regions.insert(entry.regions.begin(), entry.regions.end());
        }

        if (txn->status_known_to_region[region_id] != TxnStatus::ABORTED) {
            txn->status_known_to_region[region_id] = TxnStatus::PREPARED;
            RecordPrepared(txn, region_id, t_now_ms);
        }
    }

    void abortTxnInRegion(const std::shared_ptr<Transaction>& target_txn,
                          AbortMap& aborted_txns_map,
                          uint32_t region_id) {
        target_txn->status_known_to_region[region_id] = TxnStatus::ABORTED;
        releaseLocksInRegionOnAbort(target_txn, region_id);
        auto& entry = aborted_txns_map[{target_txn->txn_id, target_txn->attempt_count}];
        entry.txn = target_txn;
        entry.regions.insert(region_id);
    }

    /**
     * @brief Validates txn's *reads* in a remote region (paper Sec 4.4.2).
     *
     * A remote read was served speculatively from a stale snapshot, so its CSN
     * must not exceed the LSN it was read at. Home reads are ordinary snapshot
     * reads, so there is nothing to validate.
     */
    bool VerifyValidAsyncSnapshotPerRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        if (region_id == txn->home_region_id) {
            return true;
        }

        const double snapshot_time = txn->TStartMs(region_id);

        for (const auto& key : txn->read_keys) {
            if (key.region == region_id) {
                auto it_lock = lock_table.find(key);
                if (it_lock != lock_table.end() && it_lock->second.last_write_timestamp > snapshot_time) {
                    return false;
                }
            }
        }

        return true;
    }

    /// Whether a transaction other than @p txn holds the key PREPARED at @p region_id; sets
    /// @p multi_region_holder to whether it is multi-region. There is at most one: a writer
    /// prepares only after the write check finds no PREPARED writer on its keys.
    static bool HasPreparedWriter(const LockData& lock_data, const std::shared_ptr<Transaction>& txn,
                                  uint32_t region_id, bool& multi_region_holder) {
        for (const auto& w : lock_data.writers_local) {
            if (w != txn && w->status_known_to_region[region_id] == TxnStatus::PREPARED) {
                multi_region_holder = w->is_multi_region;
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Validates txn's *writes* in one region: SI first-committer-wins.
     *
     * Applies at every region, home included. A key is lost if a writer committed after txn's
     * snapshot. A key held by a writer PREPARED here blocks txn, as PostgreSQL's row lock does:
     * the holder can still abort if another region rejects it. Between two multi-region
     * transactions txn loses at once instead, the wait-die rule of Sec 6.3.4.
     */
    WriteCheck CheckSIWritePerRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id) const {
        const double snapshot_time = txn->TStartMs(region_id);
        bool blocked = false;
        for (const auto& key : txn->write_keys) {
            if (key.region != region_id) continue;
            auto it_lock = lock_table.find(key);
            if (it_lock == lock_table.end()) continue;
            if (it_lock->second.last_write_timestamp > snapshot_time) return WriteCheck::kLost;
            bool multi_region_holder = false;
            if (HasPreparedWriter(it_lock->second, txn, region_id, multi_region_holder)) {
                if (txn->is_multi_region && multi_region_holder) return WriteCheck::kLost;
                blocked = true;
            }
        }
        return blocked ? WriteCheck::kBlocked : WriteCheck::kOk;
    }

    /// Queues txn on every key of @p region_id held by a writer PREPARED there.
    void QueueBehindPreparedWriters(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        for (const auto& key : txn->write_keys) {
            if (key.region != region_id) continue;
            auto& lock_data = lock_table[key];
            bool multi_region_holder = false;
            if (HasPreparedWriter(lock_data, txn, region_id, multi_region_holder)) {
                // May duplicate a stale entry from an earlier wait; txn is woken once.
                lock_data.waiters.push_back(txn);
            }
        }
        txn->waiting_for_writers[region_id] = true;
    }

    /// PREPARED overall once PREPARED in every region.
    void MarkPreparedIfAllRegionsAre(const std::shared_ptr<Transaction>& txn) const {
        for (uint32_t r = 0; r < num_regions; ++r) {
            if (txn->status_known_to_region[r] != TxnStatus::PREPARED) return;
        }
        txn->status = TxnStatus::PREPARED;
    }

    /// Moves the waiters of a key in @p region_id to the woken list once one of its writers is released.
    void WakeWaiters(LockData& lock_data, uint32_t region_id) {
        for (const auto& waiter : lock_data.waiters) woken_waiters_.emplace_back(waiter, region_id);
        lock_data.waiters.clear();
    }

    /// (waiter, region) for keys released since the last call, in release and queue order.
    std::vector<std::pair<std::shared_ptr<Transaction>, uint32_t>> woken_waiters_;

    AbortMap VerifyNoDangerousStructures(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        AbortMap aborted_txns_map;
        if (txn->status_known_to_region[region_id] == TxnStatus::ABORTED) return aborted_txns_map;

        // Evaluate before applying: aborting as we scan made both the victim set
        // and the outcome depend on the traversal order of in_RW_conflicts,
        // which is a pointer-keyed set and so ordered by heap address.
        bool self_abort = false;
        std::vector<std::shared_ptr<Transaction>> victims;
        for (const auto& b : txn->in_RW_conflicts[region_id]) {
            if (b->status_known_to_region[region_id] == TxnStatus::ABORTED) continue;

            bool is_b_prep = (b->status_known_to_region[region_id] == TxnStatus::PREPARED);
            if ((txn->is_multi_region || b->is_multi_region) && is_b_prep) {
                self_abort = true;
                continue;
            }

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts[region_id]) {
                if (a != b && a->status_known_to_region[region_id] != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }

            if (chain_found) {
                if (is_b_prep || b->status_known_to_region[region_id] == TxnStatus::COMMITTED) {
                    self_abort = true;
                } else {
                    victims.push_back(b);
                }
            }
        }

        // txn aborting itself resolves the structures it is part of, so the
        // victims are left alone in that case.
        if (self_abort) {
            abortTxnInRegion(txn, aborted_txns_map, region_id);
            return aborted_txns_map;
        }

        // Apply in a fixed order: aborted_txns_map is an unordered_map, whose
        // iteration order depends on insertion sequence, and that order reaches
        // the event queue. txn_id alone is not unique (retries reuse it).
        std::sort(victims.begin(), victims.end(),
                  [](const std::shared_ptr<Transaction>& x, const std::shared_ptr<Transaction>& y) {
                      if (x->txn_id != y->txn_id) return x->txn_id < y->txn_id;
                      return x->attempt_count < y->attempt_count;
                  });
        for (const auto& b : victims) {
            abortTxnInRegion(b, aborted_txns_map, region_id);
        }

        for (const auto& d : txn->out_RW_conflicts[region_id]) {
            if (d->status_known_to_region[region_id] == TxnStatus::ABORTED) continue;

            bool is_d_prep = (d->status_known_to_region[region_id] == TxnStatus::PREPARED);
            bool is_d_comm = (d->status_known_to_region[region_id] == TxnStatus::COMMITTED);
            if ((txn->is_multi_region || d->is_multi_region) && (is_d_prep || is_d_comm)) {
                abortTxnInRegion(txn, aborted_txns_map, region_id);
                return aborted_txns_map;
            }
        }

        return aborted_txns_map;
    }

    /// Registers txn's reads in @p region_id. Aborts txn there on an edge txn -> writer whose
    /// writer already has an rw-antidependency to a committed txn there. @return false if it aborted txn.
    bool RegisterReadAttempt(const std::shared_ptr<Transaction>& txn, double t_now_ms, uint32_t region_id,
                             AbortMap& aborted_txns_map) {
        for (const auto& key : txn->read_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.AddActiveReader(txn);

            size_t total_writers = lock_data.writers_local.size();
            size_t inactive_writers = 0;

            for (const auto& writer : lock_data.writers_local) {
                bool is_active_or_prepared = (writer->status_known_to_region[key.region] == TxnStatus::ACTIVE ||
                                              writer->status_known_to_region[key.region] == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_writers++;
                } else if (writer != txn) {
                    writer->in_RW_conflicts[key.region].insert(txn);
                    txn->out_RW_conflicts[key.region].insert(writer);
                    if (CompletesDangerousStructureWithCommittedT3(*txn, *writer, key.region)) {
                        abortTxnInRegion(txn, aborted_txns_map, region_id);
                        return false;
                    }
                }
            }

            if (total_writers > 0 && (static_cast<double>(inactive_writers) / static_cast<double>(total_writers)) > 0.20) {
                lock_data.cleanupWritersLocal();
            }
        }
        return true;
    }

    /// Registers txn's writes in @p region_id. Aborts txn there on an edge reader -> txn if txn
    /// already has an rw-antidependency to a committed txn there, unless the reader committed
    /// strictly before it. @return false if it aborted txn.
    bool RegisterWriteAttempt(const std::shared_ptr<Transaction>& txn, double t_now_ms, uint32_t region_id,
                              AbortMap& aborted_txns_map) {
        for (const auto& key : txn->write_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.writers_local.insert(txn);

            size_t total_readers = lock_data.NumActiveReaders();
            size_t inactive_readers = 0;

            // Readers that overlapped txn here, committed ones included: their SIREAD locks outlive them.
            for (const auto& reader : lock_data.GetConcurrentReaders(txn->TStartMs(key.region))) {
                const TxnStatus status = reader->status_known_to_region[key.region];
                bool is_concurrent = (status == TxnStatus::ACTIVE || status == TxnStatus::PREPARED ||
                                      status == TxnStatus::COMMITTED);
                if (!is_concurrent) {
                    inactive_readers++;
                } else if (reader != txn) {
                    txn->in_RW_conflicts[key.region].insert(reader);
                    reader->out_RW_conflicts[key.region].insert(txn);
                    if (CompletesDangerousStructureWithCommittedT3(*reader, *txn, key.region)) {
                        abortTxnInRegion(txn, aborted_txns_map, region_id);
                        return false;
                    }
                }
            }

            if (total_readers > 0 && (static_cast<double>(inactive_readers) / static_cast<double>(total_readers)) > 0.20) {
                lock_data.cleanupReadersLocal();
            }
        }
        return true;
    }

    void ReadSnapshot(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r == txn->home_region_id) {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms;
            } else {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms - (kWRTTMs / 2.0);
            }
        }
    }
};

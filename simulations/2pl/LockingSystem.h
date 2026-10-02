#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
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
#include "simulations/core/clocks/SyncedClock.h"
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

/// Where an RO txn's read of a key can be served.
enum class RoReadPath {
    LocalLeader,       ///< At the key's leader in the txn's home region.
    RemoteLeader,      ///< At the key's leader in another region; the answer still has to travel.
    FollowerAtLeader,  ///< At the replica in the txn's home region, once it has caught up with the
                       ///< leader state that serves the read; the leader reached it at leader_time_ms.
};

/// One RO read of one key that can now be served. The LockingSystem reports every such read; the
/// simulator decides what it means for the txn (it may already have read the key another way).
struct RoKeyRead {
    std::shared_ptr<Transaction> txn;
    Key key;
    RoReadPath path;
    /// When the leader could serve the read: now for leader reads; for a follower read, when the
    /// leader applied the write that lets it through (possibly in the past). Delays on top -- the
    /// remote answer's trip, the follower's lag -- are the simulator's to add.
    double leader_time_ms{0.0};
};

struct LockGrantResult {
    std::vector<std::shared_ptr<Transaction>> read_ready_txns;
    std::vector<std::shared_ptr<Transaction>> write_ready_txns;
    std::vector<std::shared_ptr<Transaction>> aborted_txns;
    std::vector<RoKeyRead> ro_key_reads;
};

class LockingSystem {
public:
    // locks[table_name][region_id][key_id] -> LocksOfKey
    std::map<std::string, std::vector<std::vector<LocksOfKey>>> locks;

    // Keys where updates have happened and new locks could be granted
    std::set<Key, KeyCompare> updated_keys;

    explicit LockingSystem(const Database& db, bool allow_wound_after_prepare = false)
        : allow_wound_after_prepare_(allow_wound_after_prepare), num_regions_(db.kNumRegions) {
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

    /// Grants what the key's waiting queue allows, adding the txns that now hold all their read
    /// (write) locks to @p result.
    void GrantLocksIfPossible(const Key& key, LockGrantResult& result) {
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
                if (writer->write_keys_to_acquire_count_ == 0) {
                    if (ro_enabled_) RO_MarkPreparedTxn(*writer);
                    result.write_ready_txns.push_back(writer);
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
                        result.read_ready_txns.push_back(reader_txn);
                    }
                }
            }
        }

    }

    LockGrantResult RequestLock(std::shared_ptr<Transaction> txn, const Key& key, bool is_write) {
        auto& lock_of_key = GetLocksOfKey(key);
        LockGrantResult result;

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
                IsWoundable(*lock_of_key.current_writer)) {
                auto aborted = lock_of_key.current_writer;
                aborted->is_aborted = true;
                result.aborted_txns.push_back(aborted);
                ReleaseLocksInternal(*aborted, /*committed=*/false, result);
            }
        } else if (is_write && lock_of_key.state == LockState::Read) {
            std::vector<std::shared_ptr<Transaction>> readers_to_abort;
            for (const auto& reader : lock_of_key.current_readers) {
                if (reader->txn_id != txn->txn_id && reader->start_timestamp > txn->start_timestamp &&
                    IsWoundable(*reader)) {
                    readers_to_abort.push_back(reader);
                }
            }
            for (const auto& aborted : readers_to_abort) {
                aborted->is_aborted = true;
                result.aborted_txns.push_back(aborted);
                ReleaseLocksInternal(*aborted, /*committed=*/false, result);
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

        GrantLocksWherePossibleUpdatedKeys(result);
        return result;
    }

    /// Releases a committing txn's locks.
    LockGrantResult ReleaseLocks(const Transaction& txn) {
        LockGrantResult result;
        ReleaseLocksInternal(txn, /*committed=*/true, result);
        GrantLocksWherePossibleUpdatedKeys(result);
        return result;
    }

    LockGrantResult ReleaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (txn) {
            return ReleaseLocks(*txn);
        }
        return {};
    }

    // ---------------------------------------------------------------------------------------
    // RO tracking (PR_spanner_RO.md). Off unless EnableRoTracking() is called; while off, none
    // of it runs and read-write behaviour is unchanged. The LockingSystem only tells when a read
    // of a key can be served; which keys an RO txn has read, and when it is done, is the
    // simulator's to track.
    // ---------------------------------------------------------------------------------------

    /// @param clock Stamps prepares (TT.now().latest of each key's region); must read its error.
    void EnableRoTracking(std::shared_ptr<const sim_core::SyncedClock> clock) {
        assert(clock && !clock->IsUncertaintyOnly());
        ro_enabled_ = true;
        clock_ = std::move(clock);
        clock_blocked_leader_reads_.assign(num_regions_, RoReadQueue{});
        min_next_ts_.assign(num_regions_, -std::numeric_limits<double>::infinity());
    }

    bool RoTrackingEnabled() const { return ro_enabled_; }

    /// Moves RO tracking to @p now_ms: the time every later call stamps prepares and applies with,
    /// until the next one. So the simulator calls it at the start of every event, and on its
    /// ticks for stretches without events.
    ///
    /// Raises each region's min_next_ts to its TT.now().earliest and serves the leader reads that
    /// lets through.
    LockGrantResult AdvanceMinNextTs(double now_ms) {
        if (!ro_enabled_) return {};
        now_ms_ = now_ms;
        LockGrantResult result;
        for (uint32_t region = 0; region < num_regions_; ++region) {
            min_next_ts_[region] =
                std::max(min_next_ts_[region], clock_->At(region, now_ms_).Earliest());
            RoReadQueue& clock_blocked_leader_reads_region = clock_blocked_leader_reads_[region];
            while (!clock_blocked_leader_reads_region.empty() &&
                   clock_blocked_leader_reads_region.begin()->first <= min_next_ts_[region]) {
                RoRead read = clock_blocked_leader_reads_region.begin()->second;
                clock_blocked_leader_reads_region.erase(clock_blocked_leader_reads_region.begin());
                if (!read.txn->ro_completed) PlaceLeaderRead(read.txn, read.key, result);
            }
        }
        if (now_ms_ >= next_follower_sweep_ms_) {
            SweepCompletedFollowerReads();
            next_follower_sweep_ms_ = now_ms_ + kFollowerSweepIntervalMs;
        }
        return result;
    }

    /// Whether ticks still have work: leader reads waiting on a region's clock.
    bool NeedsTick() const {
        if (!ro_enabled_) return false;
        for (const auto& reads : clock_blocked_leader_reads_) {
            if (!reads.empty()) return true;
        }
        return false;
    }

    /// RO txn reaching the DB (s_read set): every key is requested in its home region -- a local
    /// key at its leader, a remote one at the local follower.
    LockGrantResult RequestRoReadLocal(const std::shared_ptr<Transaction>& txn) {
        // s_read >= now is what lets AppliedCommitsAheadOfNow::Cleanup drop applies with s_commit <= now.
        assert(ro_enabled_ && txn->s_read && *txn->s_read >= now_ms_);
        LockGrantResult result;
        // read_keys holds no duplicates: GenerateKeys never draws a key twice.
        for (const auto& key : txn->read_keys) {
            if (IsKeyLocalToTxnsHomeRegion(*txn, key)) {
                PlaceLeaderRead(txn, key, result);
            } else {
                PlaceFollowerRead(txn, key, result);
            }
        }
        return result;
    }

    /// The request has reached the remote leaders, 0.5 WRTT after RequestRoReadLocal: every key
    /// outside the txn's home region is requested at its leader. Keys the txn has meanwhile read
    /// at the follower are requested too; the simulator ignores those reads.
    LockGrantResult RequestRoReadRemote(const std::shared_ptr<Transaction>& txn) {
        assert(ro_enabled_ && txn->s_read);
        LockGrantResult result;
        if (txn->ro_completed) return result;
        for (const auto& key : txn->read_keys) {
            if (!IsKeyLocalToTxnsHomeRegion(*txn, key)) PlaceLeaderRead(txn, key, result);
        }
        return result;
    }

private:
    void GrantLocksWherePossibleUpdatedKeys(LockGrantResult& result) {
        auto keys_to_process = std::move(updated_keys);
        updated_keys.clear();
        for (const auto& key : keys_to_process) {
            GrantLocksIfPossible(key, result);
        }
    }

    /// Smallest step between two timestamps a leader assigns on a key.
    static constexpr double kTimestampStepMs = 1e-6;
    /// Every this many simulated ms, follower reads of completed txns are swept: a cold key's
    /// follower queue is otherwise never popped.
    static constexpr double kFollowerSweepIntervalMs = 1000.0;

    bool ro_enabled_{false};
    std::shared_ptr<const sim_core::SyncedClock> clock_;
    double now_ms_{0.0};
    uint32_t num_regions_{0};
    /// Heap 1, indexed by region id: the leader reads waiting for that region's min_next_ts to
    /// reach their s_read, keyed by s_read.
    std::vector<RoReadQueue> clock_blocked_leader_reads_;
    /// Indexed by region id: the running maximum of TT.now().earliest seen in that region. No
    /// write in the region can later be stamped at or below it.
    std::vector<double> min_next_ts_;
    /// Keys whose follower queue may hold entries, for the sweep.
    std::set<Key, KeyCompare> keys_with_follower_reads_;
    double next_follower_sweep_ms_{0.0};

    /// @p txn has just been granted its last write lock: each write key gets its prepare, and
    /// txn.s_commit is set to the largest s_prepare. Write locks are exclusive, so a key has at
    /// most one prepare. `latest` is TT.now().latest of the key's region.
    ///
    /// s_prepare(key) = max(latest, max_applied_commit(key) + kTimestampStepMs): a leader stamps a
    /// prepare above every timestamp it has assigned (spanner.pdf §4.2.1), applied per key since
    /// the leaders are unknown. So commit timestamps on a key only increase.
    void RO_MarkPreparedTxn(Transaction& txn) {
        double s_commit = -std::numeric_limits<double>::infinity();
        for (const auto& key : txn.write_keys) {
            KeyReadState& rs = GetLocksOfKey(key).ReadState();
            assert(!rs.pending_prepare);
            const double latest = clock_->At(key.region, now_ms_).Latest();
            const double s_prepare = std::max(latest, rs.current.max_applied_commit + kTimestampStepMs);
            rs.pending_prepare = KeyReadState::PendingPrepare{txn.txn_id, s_prepare};
            rs.current.t_min_prepared = s_prepare;
            s_commit = std::max(s_commit, s_prepare);
        }
        txn.s_commit = s_commit;
    }

    static bool IsKeyLocalToTxnsHomeRegion(const Transaction& txn, const Key& key) {
        return key.region == txn.home_region_id;
    }

    /// Adds @p txn's read of @p key, servable via @p path, to @p result.
    static void AddServableRead(LockGrantResult& result, const std::shared_ptr<Transaction>& txn,
                                const Key& key, RoReadPath path, double leader_time_ms) {
        result.ro_key_reads.push_back(RoKeyRead{txn, key, path, leader_time_ms});
    }

    /// Serves a leader read now, or parks it. The clock is checked first: until the key region's
    /// min_next_ts reaches s_read the read cannot be served whatever is prepared, so it waits in
    /// heap 1 and its prepare check happens when it leaves. A read only ever moves heap 1 ->
    /// heap 2 -> served, since min_next_ts never decreases.
    void PlaceLeaderRead(const std::shared_ptr<Transaction>& txn, const Key& key,
                         LockGrantResult& result) {
        const double s_read = *txn->s_read;
        if (s_read > min_next_ts_[key.region]) {
            clock_blocked_leader_reads_[key.region].emplace(s_read, RoRead{txn, key});
            return;
        }
        LocksOfKey& lk = GetLocksOfKey(key);
        const double t_min_prepared = lk.read_state ? lk.read_state->current.t_min_prepared
                                                    : std::numeric_limits<double>::infinity();
        if (s_read >= t_min_prepared) {
            lk.ReadState().prepare_blocked_leader_reads.emplace(s_read, RoRead{txn, key});
        } else {
            ServeLeaderRead(txn, key, result);
        }
    }

    void ServeLeaderRead(const std::shared_ptr<Transaction>& txn, const Key& key,
                         LockGrantResult& result) const {
        const RoReadPath path = IsKeyLocalToTxnsHomeRegion(*txn, key) ? RoReadPath::LocalLeader
                                                                      : RoReadPath::RemoteLeader;
        AddServableRead(result, txn, key, path, now_ms_);
    }

    /// A follower can serve s_read once it has caught up with the leader's apply of a write with
    /// s_commit > s_read: that apply also released its prepare, and every later prepare on the key
    /// is stamped above it, so nothing can block the read again.
    void PlaceFollowerRead(const std::shared_ptr<Transaction>& txn, const Key& key,
                           LockGrantResult& result) {
        const double s_read = *txn->s_read;
        LocksOfKey& lk = GetLocksOfKey(key);
        if (lk.read_state) {
            if (auto applied_at = lk.read_state->applied_commits_ahead_of_now.FirstApplyAbove(s_read)) {
                AddServableRead(result, txn, key, RoReadPath::FollowerAtLeader, *applied_at);
                return;
            }
        }
        lk.ReadState().follower_reads.emplace(s_read, RoRead{txn, key});
        keys_with_follower_reads_.insert(key);
    }

    /// A write with @p s_commit was applied to the key now: the follower reads below it can be
    /// served once the follower catches up with this apply.
    void ServeFollowerReadsBelow(KeyReadState& rs, double s_commit, LockGrantResult& result) const {
        RoReadQueue& q = rs.follower_reads;
        while (!q.empty() && q.begin()->first < s_commit) {
            RoRead read = q.begin()->second;
            q.erase(q.begin());
            if (!read.txn->ro_completed) {
                AddServableRead(result, read.txn, read.key, RoReadPath::FollowerAtLeader, now_ms_);
            }
        }
    }

    /// The prepare on a released key is gone: every leader read it blocked is served. They all
    /// passed the clock before entering heap 2, and a key has one prepare at a time.
    void ServePrepareBlockedReadsOnKey(KeyReadState& rs, LockGrantResult& result) const {
        RoReadQueue& q = rs.prepare_blocked_leader_reads;
        while (!q.empty()) {
            RoRead read = q.begin()->second;
            q.erase(q.begin());
            if (!read.txn->ro_completed) ServeLeaderRead(read.txn, read.key, result);
        }
    }

    /// Drops follower reads of completed txns, so cold keys don't keep them for the whole run.
    void SweepCompletedFollowerReads() {
        for (auto key_it = keys_with_follower_reads_.begin(); key_it != keys_with_follower_reads_.end();) {
            RoReadQueue& q = GetLocksOfKey(*key_it).ReadState().follower_reads;
            std::erase_if(q, [](const auto& entry) { return entry.second.txn->ro_completed; });
            key_it = q.empty() ? keys_with_follower_reads_.erase(key_it) : std::next(key_it);
        }
    }

    /// Keys that have had a waiter queued at some point and may still have one. A superset of the
    /// truly contended keys, trimmed lazily by SampleWaitingQueues. Mutable because sampling is
    /// logically a read.
    mutable std::set<Key, KeyCompare> keys_with_waiters_;

    size_t total_locks_{0};
    bool allow_wound_after_prepare_{false};

    /// A txn holding all its locks is prepared (or, at its home region, committing) and cannot
    /// be wounded.
    bool IsWoundable(const Transaction& holder) const {
        return allow_wound_after_prepare_ || !holder.IsPrepared();
    }

    /// @param committed Whether @p txn commits (and its writes apply at s_commit) or aborts.
    /// @param result Receives the RO reads the release makes servable.
    void ReleaseLocksInternal(const Transaction& txn, bool committed, LockGrantResult& result) {
        if (ro_enabled_) RO_EnableReadsAfterPreparedReleased(txn, committed, result);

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

    /// Drops @p txn's prepares; on commit its writes become applied at s_commit.
    ///
    /// A committing txn holds every write lock, so it is prepared on each of its keys. An aborting
    /// (wounded) one may not be: it may not have prepared at all, or still be waiting for a key
    /// another txn holds and has prepared -- those keys are skipped.
    void RO_EnableReadsAfterPreparedReleased(const Transaction& txn, bool committed,
                                             LockGrantResult& result) {
        for (const auto& key : txn.write_keys) {
            LocksOfKey& lk = GetLocksOfKey(key);
            const bool prepared_here = lk.read_state && lk.read_state->IsPreparedBy(txn.txn_id);
            assert(prepared_here || !committed);
            if (!prepared_here) continue;
            KeyReadState& rs = *lk.read_state;
            assert(!committed || txn.s_commit);
            rs.ReleasePrepare(committed ? txn.s_commit : std::nullopt);
            if (committed) {
                rs.applied_commits_ahead_of_now.Record(now_ms_, *txn.s_commit);
                rs.applied_commits_ahead_of_now.Cleanup(now_ms_);
                ServeFollowerReadsBelow(rs, *txn.s_commit, result);
            }
            ServePrepareBlockedReadsOnKey(rs, result);
        }
    }
};

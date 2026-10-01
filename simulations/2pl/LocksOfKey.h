#pragma once

#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <vector>
#include "Transaction.h"

enum class LockState {
    None,
    Read,
    Write
};

enum class LockAccessType {
    Read,
    Write
};

struct LockRequest {
    std::shared_ptr<Transaction> txn;
    LockAccessType type;
};

struct TxnPtrCompare {
    bool operator()(const std::shared_ptr<Transaction>& a, const std::shared_ptr<Transaction>& b) const {
        if (!a || !b) return a < b;
        return a->txn_id < b->txn_id;
    }
};

struct LockRequestPriorityCompare {
    bool operator()(const LockRequest& a, const LockRequest& b) const {
        if (!a.txn || !b.txn) return a.txn > b.txn;
        if (a.txn->start_timestamp != b.txn->start_timestamp) {
            return a.txn->start_timestamp > b.txn->start_timestamp; // min-heap by start_timestamp
        }
        return a.txn->txn_id > b.txn->txn_id;
    }
};

/// One RO transaction's read of one key, waiting for the key's leader or follower to catch up.
struct RoRead {
    double s_read{0.0};
    std::shared_ptr<Transaction> txn;
};

/// Min-heap by s_read; txn_id breaks ties so the pop order is deterministic.
struct RoReadLater {
    bool operator()(const RoRead& a, const RoRead& b) const {
        if (a.s_read != b.s_read) return a.s_read > b.s_read;
        return a.txn->txn_id > b.txn->txn_id;
    }
};

using RoReadHeap = std::priority_queue<RoRead, std::vector<RoRead>, RoReadLater>;

/// The leader's state of one key, as far as RO reads care.
struct LeaderSnapshot {
    /// s_prepare of the write prepared on the key and not yet applied; infinity if none.
    double t_min_prepared{std::numeric_limits<double>::infinity()};
    /// s_commit of the latest write applied to the key; only grows.
    double max_applied_commit{-std::numeric_limits<double>::infinity()};
};

/// The leader's snapshots of one key over time, as followers see them: a follower lags the leader
/// by a fixed delay, so it reads the snapshot that was in force that long ago.
class LeaderHistory {
public:
    /// The leader's state becomes @p snapshot at @p leader_time_ms. Times must not decrease.
    void Record(double leader_time_ms, const LeaderSnapshot& snapshot) {
        entries_[leader_time_ms] = snapshot;
    }

    /// The snapshot in force at @p leader_time_ms; the default (untouched key) before any entry.
    LeaderSnapshot At(double leader_time_ms) const {
        auto it = entries_.upper_bound(leader_time_ms);
        if (it == entries_.begin()) return LeaderSnapshot{};
        return std::prev(it)->second;
    }

    /// Drops what no follower can still read at @p now_ms: every entry older than the last one at
    /// or before now - @p follower_delay_ms, which stays as the baseline.
    void Cleanup(double now_ms, double follower_delay_ms) {
        auto baseline = entries_.upper_bound(now_ms - follower_delay_ms);
        if (baseline == entries_.begin()) return;
        entries_.erase(entries_.begin(), std::prev(baseline));
    }

    /// Whether a replica whose state is @p snapshot can serve a read at @p s_read: a write with
    /// s_commit > s_read has been applied (t_Paxos_safe >= s_read), and no write prepared at or
    /// below s_read is pending (t_TM_safe >= s_read).
    static bool CanServe(const LeaderSnapshot& snapshot, double s_read) {
        return snapshot.max_applied_commit > s_read && snapshot.t_min_prepared > s_read;
    }

private:
    /// Leader time -> the snapshot in force from that time until the next entry. Only changes are
    /// recorded, so the state at any time is the last entry at or before it.
    std::map<double, LeaderSnapshot> entries_;
};

/// RO tracking state of one key, at the key's leader in its home region. See PR_spanner_RO.md.
struct KeyReadState {
    /// Write locks are exclusive, so at most one transaction is prepared on a key at a time.
    struct PendingPrepare {
        TxnId txn_id{0};
        double s_prepare{0.0};
    };
    std::optional<PendingPrepare> pending_prepare;

    LeaderSnapshot current;
    LeaderHistory history;

    /// Leader reads blocked by pending_prepare (s_read >= t_min_prepared).
    RoReadHeap prepare_blocked_leader_reads;
    /// Follower reads of this key, waiting for the delayed leader state to cover s_read.
    RoReadHeap follower_reads;
};

class LocksOfKey {
public:
    LockState state{LockState::None};

    std::shared_ptr<Transaction> current_writer{nullptr};
    std::set<std::shared_ptr<Transaction>, TxnPtrCompare> current_readers;

    std::priority_queue<LockRequest, std::vector<LockRequest>, LockRequestPriorityCompare> waiting_queue;

    /// Null until RO tracking first touches the key, so untouched keys cost one pointer. A
    /// shared_ptr rather than unique_ptr keeps LocksOfKey copyable for LockingSystem's row setup.
    std::shared_ptr<KeyReadState> read_state;

    KeyReadState& ReadState() {
        if (!read_state) read_state = std::make_shared<KeyReadState>();
        return *read_state;
    }
};

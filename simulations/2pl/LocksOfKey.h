#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <vector>
#include <assert.h>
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
    std::shared_ptr<Transaction> txn;
    Key key;
};

/// Waiting reads keyed by s_read, so the ones a new bound lets through are a prefix. Equal s_reads
/// keep insertion order. Entries of completed txns are dropped lazily.
using RoReadQueue = std::multimap<double, RoRead>;

/// The leader's state of one key, as far as RO reads care.
struct LeaderSnapshot {
    /// s_prepare of the write prepared on the key and not yet applied; infinity if none.
    double t_min_prepared{std::numeric_limits<double>::infinity()};
    /// s_commit of the latest write applied to the key; only grows.
    double max_applied_commit{-std::numeric_limits<double>::infinity()};
};

/// The writes applied to one key at its leader, as (leader time, s_commit), answering when a
/// follower read arriving now could first have been served. Both columns increase:
/// RO_MarkPreparedTxn stamps every write above the key's last applied commit.
class AppliedCommitsAheadOfNow {
public:
    void Record(double leader_time_ms, double s_commit) { entries_.emplace_back(leader_time_ms, s_commit); }

    /// The leader time of the first apply with s_commit > @p s_read, if any is still logged.
    std::optional<double> FirstApplyAbove(double s_read) const {
        auto it = std::upper_bound(entries_.begin(), entries_.end(), s_read,
                                   [](double s, const auto& entry) { return s < entry.second; });
        if (it == entries_.end()) return std::nullopt;
        return it->first;
    }

    /// Drops the applies with s_commit <= @p now_ms. A follower read is placed when its txn
    /// arrives, with s_read = TT.now().latest >= now, so such an apply can never be the first
    /// one above its s_read.
    void Cleanup(double now_ms) {
        while (!entries_.empty() && entries_.front().second <= now_ms) entries_.pop_front();
    }

private:
    std::deque<std::pair<double, double>> entries_;
};

/// RO tracking state of one key, at the key's leader in its home region. See PR_spanner_RO.md.
struct KeyReadState {
    /// Write locks are exclusive, so at most one transaction is prepared on a key at a time.
    struct PendingPrepare {
        TxnId txn_id{0};
        double s_prepare{0.0};
    };
    std::optional<PendingPrepare> pending_prepare;

    bool IsPreparedBy(TxnId txn_id) const {
        return pending_prepare && pending_prepare->txn_id == txn_id;
    }

    /// The pending prepare ends: its txn aborts (@p s_commit empty), or commits and its write is
    /// applied at *s_commit, which RO_MarkPreparedTxn made larger than any commit applied before.
    void ReleasePrepare(std::optional<double> s_commit) {
        assert(pending_prepare);
        pending_prepare.reset();
        current.t_min_prepared = std::numeric_limits<double>::infinity();
        if (s_commit) {
            assert(*s_commit > current.max_applied_commit);
            current.max_applied_commit = *s_commit;
        }
    }

    LeaderSnapshot current;
    AppliedCommitsAheadOfNow applied_commits_ahead_of_now;

    /// Leader reads blocked by pending_prepare (s_read >= t_min_prepared).
    RoReadQueue prepare_blocked_leader_reads;
    /// Follower reads of this key, waiting for a write with s_commit > s_read to be applied.
    RoReadQueue follower_reads;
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

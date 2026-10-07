#pragma once

#include <cstddef>
#include <limits>
#include <memory>
#include <queue>
#include <utility>
#include <vector>

namespace sim_core {

/**
 * The active transaction attempts of a run, ordered by T_start, so the earliest T_start of any
 * active attempt is at hand (PR_Siread.md, step 3). A committed reader's SIREAD locks are needed
 * only while some active attempt started before it committed.
 *
 * Finished attempts are removed lazily: PopFinished() drops them only once they reach the head.
 * An attempt counts as finished once its status is COMMITTED or ABORTED.
 */
template <typename TxnT>
class ActiveTxnsByTStart {
public:
    /// Called once per attempt, when its snapshot is taken.
    void Add(std::shared_ptr<TxnT> txn, double t_start_ms) { heap_.emplace(t_start_ms, std::move(txn)); }

    /// Pops finished attempts off the head until the head is active. @return How many were popped.
    size_t PopFinished() {
        size_t popped = 0;
        while (!heap_.empty() && IsFinished(*heap_.top().second)) {
            heap_.pop();
            ++popped;
        }
        return popped;
    }

    /// The earliest T_start of any active attempt, or +infinity if none is. Exact right after
    /// PopFinished(); otherwise a finished head can make it too early, which is conservative.
    double EarliestTStartMs() const {
        return heap_.empty() ? std::numeric_limits<double>::infinity() : heap_.top().first;
    }

    /// The attempt with the earliest T_start, or null. Active right after PopFinished().
    const TxnT* Earliest() const { return heap_.empty() ? nullptr : heap_.top().second.get(); }

    void Clear() { heap_ = {}; }

private:
    using Entry = std::pair<double, std::shared_ptr<TxnT>>;
    struct LaterTStart {
        bool operator()(const Entry& a, const Entry& b) const { return a.first > b.first; }
    };

    static bool IsFinished(const TxnT& txn) {
        using Status = decltype(txn.status);
        return txn.status == Status::COMMITTED || txn.status == Status::ABORTED;
    }

    std::priority_queue<Entry, std::vector<Entry>, LaterTStart> heap_;
};

}  // namespace sim_core

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

/// A write a remote adjudicator has validated but whose outcome it has not learnt yet
/// (PR_dsql_per_region.md).
struct PendingWrite {
    uint64_t txn_id{0};
    int attempt{0};
    /// The adjudicator's proposed commit timestamp; the final one is at least this.
    double t_commit{0.0};
};

/// What a region's adjudicator knows about one key homed in it: the stack of latest writes.
/// Writes still in flight sit on top; those known to be committed collapse into the
/// highest committed timestamp, and aborted ones are dropped.
class AccessDataOfKey {
public:
    double last_commit_timestamp_{0.0};
    /// Oldest first. Lives for the 0.5 WRTT between a decision and its arrival in the region.
    std::vector<PendingWrite> pending_writes_;

    explicit AccessDataOfKey(double last_commit_ts = 0.0)
        : last_commit_timestamp_(last_commit_ts) {}

    /// Whether a committed or pending write is stamped after @p t_read. Claims are pushed with
    /// non-decreasing stamps, so the newest one decides.
    bool WrittenAfter(double t_read) const {
        if (last_commit_timestamp_ > t_read) return true;
        for (auto it = pending_writes_.rbegin(); it != pending_writes_.rend(); ++it) {
            if (it->t_commit > t_read) return true;
        }
        return false;
    }

    void Claim(uint64_t txn_id, int attempt, double t_commit) {
        pending_writes_.push_back(PendingWrite{txn_id, attempt, t_commit});
    }

    /// Drops the claim of @p txn_id's @p attempt; committed at @p t_commit, it becomes the last
    /// committed write.
    void Resolve(uint64_t txn_id, int attempt, std::optional<double> t_commit) {
        pending_writes_.erase(
            std::remove_if(pending_writes_.begin(), pending_writes_.end(),
                           [&](const PendingWrite& p) {
                               return p.txn_id == txn_id && p.attempt == attempt;
                           }),
            pending_writes_.end());
        if (t_commit) last_commit_timestamp_ = std::max(last_commit_timestamp_, *t_commit);
    }
};

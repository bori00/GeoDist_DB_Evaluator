#pragma once

#include <algorithm>
#include <deque>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include "Transaction.h"

/// A writer PREPARED on a key in its region, kept until every region knows its outcome.
struct PreparedWriter {
    std::shared_ptr<Transaction> txn;
    double prepared_at_ms{0.0};
    /// Commit, or abort, in the key's region.
    std::optional<double> released_at_ms;
    /// Txns whose snapshot waits for this writer's release.
    std::vector<std::shared_ptr<Transaction>> snapshot_waiters;
};

class LockData {
public:
    /// In prepared_at order. Only the back entry can be unreleased: a key has at most one
    /// PREPARED writer at a time.
    std::deque<PreparedWriter> prepared_writers;

    /// @throws std::logic_error if the key already has an unreleased PREPARED writer.
    void AddPrepared(const std::shared_ptr<Transaction>& txn, double t_ms) {
        if (!prepared_writers.empty() && !prepared_writers.back().released_at_ms) {
            throw std::logic_error("Txn " + std::to_string(txn->txn_id) + " prepared on a key still held PREPARED by txn " +
                                   std::to_string(prepared_writers.back().txn->txn_id));
        }
        prepared_writers.push_back(PreparedWriter{txn, t_ms, std::nullopt, {}});
    }

    /// Releases txn's entry, the unreleased back one; a no-op if txn never prepared here (an
    /// ACTIVE writer's abort). @return Its snapshot waiters.
    std::vector<std::shared_ptr<Transaction>> MarkReleased(const std::shared_ptr<Transaction>& txn, double t_ms) {
        if (prepared_writers.empty()) return {};
        auto& entry = prepared_writers.back();
        if (entry.txn != txn || entry.released_at_ms) return {};
        entry.released_at_ms = t_ms;
        return std::exchange(entry.snapshot_waiters, {});
    }

    /// Drops entries whose release every region knows of by @p t_ms.
    void PruneKnownEverywhere(double t_ms, double half_wrtt_ms) {
        while (!prepared_writers.empty() && prepared_writers.front().released_at_ms &&
               *prepared_writers.front().released_at_ms <= t_ms - half_wrtt_ms) {
            prepared_writers.pop_front();
        }
    }

    std::unordered_set<std::shared_ptr<Transaction>> writers_local;
    /// CSN of the latest committed writer, stamped by ConcurrencyController::Commit.
    /// Monotonic, so the latest one alone answers "did anyone commit after my
    /// snapshot?". 0.0 means never written.
    double last_write_timestamp{0.0};
    /// Writers blocked on this key's PREPARED writer, in arrival order.
    std::vector<std::shared_ptr<Transaction>> waiters;

    LockData() = default;

    void AddActiveReader(const std::shared_ptr<Transaction>& txn) { active_readers_.insert(txn); }

    /// An aborted reader's reads do not matter, so it is dropped at once.
    void RemoveActiveReaderOnAbort(const std::shared_ptr<Transaction>& txn) { active_readers_.erase(txn); }

    /// A committed reader keeps its SIREAD lock (PR_Siread.md). Readers commit in time order, so
    /// appending keeps committed_readers_with_siread_locks_ sorted by T_commit.
    void MoveReaderToCommitted(const std::shared_ptr<Transaction>& txn) {
        if (active_readers_.erase(txn) == 0) return;
        committed_readers_with_siread_locks_.emplace_back(txn->TCommitMs(), txn);
    }

    size_t NumActiveReaders() const { return active_readers_.size(); }

    /// The readers a writer whose snapshot was taken at @p t_start_ms overlaps: every active one,
    /// and every committed one with T_commit > @p t_start_ms.
    std::vector<std::shared_ptr<Transaction>> GetConcurrentReaders(double t_start_ms) const {
        std::vector<std::shared_ptr<Transaction>> readers(active_readers_.begin(), active_readers_.end());
        auto it = std::upper_bound(committed_readers_with_siread_locks_.begin(),
                                   committed_readers_with_siread_locks_.end(), t_start_ms,
                                   [](double t, const auto& entry) { return t < entry.first; });
        for (; it != committed_readers_with_siread_locks_.end(); ++it) readers.push_back(it->second);
        return readers;
    }

    /// Drops the SIREAD locks of readers with T_commit <= @p t_ms.
    void DropSireadLocksCommittedBy(double t_ms) {
        while (!committed_readers_with_siread_locks_.empty() &&
               committed_readers_with_siread_locks_.front().first <= t_ms) {
            committed_readers_with_siread_locks_.pop_front();
        }
    }

    void cleanupWritersLocal() {
        for (auto it = writers_local.begin(); it != writers_local.end(); ) {
            const auto& w = *it;
            if (w->status == TxnStatus::ABORTED || w->end_timestamp.has_value()) {
                it = writers_local.erase(it);
            } else {
                ++it;
            }
        }
    }

    void cleanupReadersLocal() {
        for (auto it = active_readers_.begin(); it != active_readers_.end(); ) {
            const auto& r = *it;
            if (r->status == TxnStatus::ABORTED || r->end_timestamp.has_value()) {
                it = active_readers_.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    std::unordered_set<std::shared_ptr<Transaction>> active_readers_;
    /// (T_commit, reader), increasing in T_commit.
    std::deque<std::pair<double, std::shared_ptr<Transaction>>> committed_readers_with_siread_locks_;
};

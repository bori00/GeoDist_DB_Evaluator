#pragma once

#include <memory>
#include <vector>
#include <string>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include "simulations/core/workload/Key.h"
#include "Transaction.h"
#include "DeadlockDetector.h"

/**
 * @brief Transaction lifecycle event status emitted by ConcurrencyController rules.
 */
enum class TxnEventStatus {
    READ_SUCCESS,                  ///< Read request succeeded without encountering uncommitted write intents or timestamp pushes.
    READ_REFRESH_NEEDED_FOR_READ,  ///< Read encountered a higher timestamp write; read refresh validation is required.
    WRITE_SUCCESS_ON_KEY,                   ///< Write intent successfully acquired/placed on key.
    READ_REFRESH_NEEDED_FOR_WRITE, ///< Write intent placement encountered conflict; read refresh validation is required.
    ABORTED                        ///< Transaction aborted due to deadlock or failed read refresh.
};

/**
 * @brief Status change notification returned by ConcurrencyController operations.
 */
struct TxnStatusChange {
    TxnPtr txn{nullptr};                        ///< Transaction instance affected.
    TxnEventStatus status{TxnEventStatus::READ_SUCCESS}; ///< Emitted status.
    double new_pushed_timestamp{0.0};           ///< Target timestamp for read refresh if required.

    bool operator==(const TxnStatusChange& other) const {
        return txn == other.txn && status == other.status && new_pushed_timestamp == other.new_pushed_timestamp;
    }
};

/**
 * @brief Information about a transaction stalled waiting for write intent lock release on a key.
 */
struct BlockedWriteInfo {
    std::weak_ptr<Transaction> txn;             ///< Weak pointer to stalled transaction.
    Key key;                                    ///< Key where write intent stall occurred.
    /// txn's read_refresh_for_write_count at registration; a refresh re-requests every key, so older entries are stale.
    uint32_t epoch{0};

    bool IsStale(const Transaction& t) const { return epoch != t.read_refresh_for_write_count; }
};

/**
 * @brief Information about a transaction stalled waiting for READ lock/intent release across regions.
 */
struct ReadBlockedTxnInfo {
    std::weak_ptr<Transaction> txn;             ///< Weak pointer to stalled transaction.
    /// Region ID -> Set of active transactions blocking reads in that region.
    std::unordered_map<uint32_t, std::unordered_set<TxnPtr>> regional_blockers;
    /// Flag indicating that a read refresh has been requested and is currently pending.
    bool is_read_refresh_requested{false};

    bool IsBlocked() const {
        if (is_read_refresh_requested) {
            return true;
        }
        for (const auto& [reg_id, blockers] : regional_blockers) {
            if (!blockers.empty()) return true;
        }
        return false;
    }
};

/**
 * @brief Value record in key MVCC history.
 */
struct MvccValue {
    TxnPtr writer{nullptr};                     ///< Pointer to transaction that wrote/intent-stenciled this MVCC record.
};

/**
 * @brief MVCC history record and reader timestamp tracking for a specific database Key.
 */
struct KeyData {
    /// Ordered map: timestamp -> MvccValue (stores committed MVCC records only).
    std::map<double, MvccValue> mvcc_history;
    /// Pointer to the single active transaction currently holding a write intent on this key, or nullptr if unlocked.
    TxnPtr active_write_intent{nullptr};
    /// Timestamp of the latest reader on this key (used for timestamp pushing).
    double latest_read_timestamp{0.0};
};

/**
 * @brief Concurrency Controller implementing CockroachDB serializable MVCC and SSI write-intent locking.
 * 
 * Tracks global `key_table_` MVCC histories, maintains read/write dependency graphs (`read_blocked_txns_`, `write_dependents_of_`),
 * detects cycles using `deadlock_detector_`, and performs periodic MVCC garbage collection.
 */
class ConcurrencyController {
private:
    /// Global key-value store mapping database Key to its MVCC history and lock state.
    std::unordered_map<Key, KeyData> key_table_;
    /// Deadlock detector graph tracking transaction dependency cycles.
    DeadlockDetector deadlock_detector_;

    /// Dependency tracking for READ stalls (tracked per region in regional_blockers).
    std::unordered_map<TxnPtr, ReadBlockedTxnInfo> read_blocked_txns_;
    std::unordered_map<TxnPtr, std::unordered_map<TxnId, std::weak_ptr<Transaction>>> read_dependents_of_;

    /// Dependency tracking for WRITE stalls: mapping blocker transaction -> list of blocked (txn, key) pairs
    std::unordered_map<TxnPtr, std::vector<BlockedWriteInfo>> write_dependents_of_;

    /// Counter for aborts caused by deadlock cycle detection.
    size_t deadlock_aborts_count_{0};

    // Regional RequestRead helper: executes RequestRead for keys in region_id
    std::optional<TxnStatusChange> RequestRead(const TxnPtr& txn, uint32_t region_id);

public:
    ConcurrencyController();
    explicit ConcurrencyController(uint32_t seed);

    // Global RequestRead across all regions present in txn->read_keys
    std::optional<TxnStatusChange> RequestRead(const TxnPtr& txn);

    // Per-key RequestWrite: executes RequestWrite for a specific key
    std::vector<TxnStatusChange> RequestWrite(const TxnPtr& txn, const Key& key);

    // Verifies whether Read Refresh is successful for txn up to target_timestamp.
    // Checks if any writes occurred on txn's read_keys in (txn->commit_timestamp, target_timestamp].
    // Returns true if no updates occurred (success), false if updates occurred (failure).
    bool VerifyReadRefreshSuccessful(const TxnPtr& txn, double target_timestamp);

    // Called when a transaction finalizes (commits or aborts).
    // Decrements remaining blocker counts for read and write dependents and re-evaluates them when blockers reach 0.
    std::vector<TxnStatusChange> OnTxnFinalized(const TxnPtr& finalized_txn);

    // Removes write intents previously placed by txn in key_table_ and unblocks dependents
    std::vector<TxnStatusChange> RemoveTxnWriteIntents(const TxnPtr& txn);

    // Garbage collects MVCC history entries with timestamps < watermark_timestamp, keeping at most 1 entry <= watermark_timestamp per key.
    void GarbageCollectMVCC(double watermark_timestamp);

    size_t GetDeadlockAbortsCount() const { return deadlock_aborts_count_; }

    /**
     * @brief Histogram of per-key wait depth: entry `i` counts the keys with exactly `i` waiters.
     *
     * Cockroach has no lock queue to measure, so the analogue of 2PL's waiting queue is the set of
     * transactions stalled on a key's write intent: `write_dependents_of_` maps the intent holder
     * to everything blocked behind it, and the key each of those is blocked on. That is the same
     * quantity in protocol terms -- transactions that cannot proceed until the current holder of
     * this key finishes -- and it is what the two simulators' plots compare.
     *
     * Read stalls are deliberately not counted. A blocked read is tracked per *region* rather than
     * per key (ReadBlockedTxnInfo::regional_blockers), so it cannot be attributed to one key
     * without inventing an attribution.
     *
     * @param total_keys Every key the database declares. The blocked entries are sparse, so this
     *        supplies entry 0 -- the keys nobody is waiting on.
     */
    std::vector<size_t> GetWaitingQueueDepthHistogram(size_t total_keys) const {
        std::unordered_map<Key, size_t> waiters_per_key;
        for (const auto& [blocker, blocked_list] : write_dependents_of_) {
            for (const auto& blocked : blocked_list) {
                // Weak: a transaction that has since been destroyed is no longer waiting.
                auto blocked_txn = blocked.txn.lock();
                if (!blocked_txn || blocked.IsStale(*blocked_txn)) continue;
                ++waiters_per_key[blocked.key];
            }
        }

        std::vector<size_t> histogram(1, 0);
        size_t contended = 0;
        for (const auto& [key, depth] : waiters_per_key) {
            if (depth == 0) continue;
            if (depth >= histogram.size()) histogram.resize(depth + 1, 0);
            ++histogram[depth];
            ++contended;
        }
        histogram[0] = (total_keys > contended) ? (total_keys - contended) : 0;
        return histogram;
    }
};

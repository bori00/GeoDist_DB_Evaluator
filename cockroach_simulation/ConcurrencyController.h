#pragma once

#include <memory>
#include <vector>
#include <string>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include "Key.h"
#include "Transaction.h"
#include "DeadlockDetector.h"

/**
 * @brief Transaction lifecycle event status emitted by ConcurrencyController rules.
 */
enum class TxnEventStatus {
    READ_SUCCESS,                  ///< Read request succeeded without encountering uncommitted write intents or timestamp pushes.
    READ_REFRESH_NEEDED_FOR_READ,  ///< Read encountered a higher timestamp write; read refresh validation is required.
    WRITE_SUCCESS_IN_REGION,                 ///< Write intent successfully acquired/placed on key region.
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
 * @brief Information about a transaction stalled waiting for write intent lock release in a specific region.
 */
struct BlockedTxnInfo {
    std::weak_ptr<Transaction> txn;             ///< Weak pointer to stalled transaction.
    uint32_t region_id{0};                      ///< Region ID where write intent stall occurred.
    int remaining_blockers_count{0};            ///< Number of active blocking transactions held.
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
 * Tracks global `key_table_` MVCC histories, maintains read/write dependency graphs (`read_blocked_txns_`, `write_blocked_txns_`),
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

    /// Dependency tracking for WRITE stalls (handled per region: region_id -> map).
    std::unordered_map<uint32_t, std::unordered_map<TxnPtr, BlockedTxnInfo>> write_blocked_txns_;
    std::unordered_map<uint32_t, std::unordered_map<TxnPtr, std::vector<std::weak_ptr<Transaction>>>> write_dependents_of_;

    /// Counter for aborts caused by deadlock cycle detection.
    size_t deadlock_aborts_count_{0};

    // Regional RequestRead helper: executes RequestRead for keys in region_id
    std::optional<TxnStatusChange> RequestRead(const TxnPtr& txn, uint32_t region_id);

public:
    ConcurrencyController();
    explicit ConcurrencyController(uint32_t seed);

    // Global RequestRead across all regions present in txn->read_keys
    std::optional<TxnStatusChange> RequestRead(const TxnPtr& txn);

    // Regional RequestWrite: executes RequestWrite for write keys in region_id
    std::vector<TxnStatusChange> RequestWrite(const TxnPtr& txn, uint32_t region_id);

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
};

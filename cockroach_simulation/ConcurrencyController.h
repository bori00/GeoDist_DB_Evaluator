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

enum class TxnEventStatus {
    READ_SUCCESS,
    READ_REFRESH_NEEDED_FOR_READ,
    WRITE_SUCCESS,
    READ_REFRESH_NEEDED_FOR_WRITE,
    ABORTED
};

struct TxnStatusChange {
    TxnPtr txn{nullptr};
    TxnEventStatus status{TxnEventStatus::READ_SUCCESS};
    double new_pushed_timestamp{0.0};

    bool operator==(const TxnStatusChange& other) const {
        return txn == other.txn && status == other.status && new_pushed_timestamp == other.new_pushed_timestamp;
    }
};

struct BlockedTxnInfo {
    std::weak_ptr<Transaction> txn;
    uint32_t region_id{0};
    int remaining_blockers_count{0};
};

struct MvccValue {
    TxnPtr writer{nullptr};
};

struct KeyData {
    // Ordered map: timestamp -> MvccValue (stores both committed and uncommitted write intents)
    std::map<double, MvccValue> mvcc_history;
    // Timestamp of the latest reader on this key
    double latest_read_timestamp{0.0};
};

class ConcurrencyController {
private:
    std::unordered_map<Key, KeyData> key_table_;
    DeadlockDetector deadlock_detector_;

    // Dependency tracking for READ stalls (handled globally)
    std::unordered_map<TxnPtr, BlockedTxnInfo> read_blocked_txns_;
    std::unordered_map<TxnPtr, std::vector<std::weak_ptr<Transaction>>> read_dependents_of_;

    // Dependency tracking for WRITE stalls (handled per region: region_id -> map)
    std::unordered_map<uint32_t, std::unordered_map<TxnPtr, BlockedTxnInfo>> write_blocked_txns_;
    std::unordered_map<uint32_t, std::unordered_map<TxnPtr, std::vector<std::weak_ptr<Transaction>>>> write_dependents_of_;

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

    // Key data & stall queries
    const KeyData* GetKeyData(const Key& key) const;
    KeyData* GetKeyDataMutable(const Key& key);
    const BlockedTxnInfo* GetReadBlockedTxnInfo(const TxnPtr& txn) const;
    const BlockedTxnInfo* GetWriteBlockedTxnInfo(const TxnPtr& txn, uint32_t region_id) const;
    DeadlockDetector& GetDeadlockDetector() { return deadlock_detector_; }
    void Clear();
};

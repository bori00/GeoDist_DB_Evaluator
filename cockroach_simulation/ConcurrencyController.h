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

enum class StallType {
    STALLED_ON_READ,
    STALLED_ON_WRITE
};

struct BlockedTxnInfo {
    std::weak_ptr<Transaction> txn;
    StallType stall_type{StallType::STALLED_ON_READ};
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

    // Stall dependency tracking using dependents_of_
    std::unordered_map<TxnPtr, BlockedTxnInfo> blocked_txns_;
    std::unordered_map<TxnPtr, std::vector<std::weak_ptr<Transaction>>> dependents_of_;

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
    // Decrements remaining blocker counts for dependents and re-evaluates them when blockers reach 0.
    std::vector<TxnStatusChange> OnTxnFinalized(const TxnPtr& finalized_txn);

    // Key data & stall queries
    const KeyData* GetKeyData(const Key& key) const;
    KeyData* GetKeyDataMutable(const Key& key);
    const BlockedTxnInfo* GetBlockedTxnInfo(const TxnPtr& txn) const;
    DeadlockDetector& GetDeadlockDetector() { return deadlock_detector_; }
    void Clear();
};

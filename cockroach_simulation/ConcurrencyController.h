#pragma once

#include <memory>
#include <vector>
#include <string>
#include <unordered_map>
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

public:
    ConcurrencyController();
    explicit ConcurrencyController(uint32_t seed);

    // Executes RequestRead for a transaction in a specified region.
    // Returns a vector of TxnStatusChange for transactions whose status changed.
    // Ignores keys that do not belong to region_id. Stalled transactions are not reported.
    std::vector<TxnStatusChange> RequestRead(const TxnPtr& txn, uint32_t region_id);

    // Key data queries
    const KeyData* GetKeyData(const Key& key) const;
    KeyData* GetKeyDataMutable(const Key& key);
    DeadlockDetector& GetDeadlockDetector() { return deadlock_detector_; }
    void Clear();
};

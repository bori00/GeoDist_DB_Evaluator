#pragma once

#include <memory>
#include <vector>
#include <string>
#include <unordered_map>
#include <map>
#include "Key.h"
#include "Transaction.h"
#include "DeadlockDetector.h"

enum class ReadResultStatus {
    SUCCESS,
    STALLED,
    REFRESH_REQUIRED,
    ABORTED
};

struct ReadResult {
    ReadResultStatus status{ReadResultStatus::SUCCESS};
    double new_pushed_timestamp{0.0};
    TxnPtr blocking_txn{nullptr};
    std::vector<TxnPtr> deadlock_aborts;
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
    // Ignores keys that do not belong to region_id.
    ReadResult RequestRead(const TxnPtr& txn, uint32_t region_id);

    // Key data queries
    const KeyData* GetKeyData(const Key& key) const;
    KeyData* GetKeyDataMutable(const Key& key);
    DeadlockDetector& GetDeadlockDetector() { return deadlock_detector_; }
    void Clear();
};

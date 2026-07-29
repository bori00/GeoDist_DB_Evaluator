#pragma once

#include <cstdint>
#include <memory>
#include <queue>
#include <set>
#include <vector>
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

class LocksOfKey {
public:
    LockState state{LockState::None};
    size_t num_waiting_writers{0};

    std::shared_ptr<Transaction> current_writer{nullptr};
    std::set<std::shared_ptr<Transaction>, TxnPtrCompare> current_readers;

    std::priority_queue<LockRequest, std::vector<LockRequest>, LockRequestPriorityCompare> waiting_queue;
};

#pragma once

#include <cstdint>
#include <memory>
#include <queue>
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
    size_t num_active_readers{0};

    std::priority_queue<LockRequest, std::vector<LockRequest>, LockRequestPriorityCompare> waiting_queue;
};

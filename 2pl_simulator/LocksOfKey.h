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

struct TxnPtrCompare {
    bool operator()(const std::shared_ptr<Transaction>& a, const std::shared_ptr<Transaction>& b) const {
        if (!a || !b) return a < b;
        return a->txn_id < b->txn_id;
    }
};

struct TxnPriorityCompare {
    bool operator()(const std::shared_ptr<Transaction>& a, const std::shared_ptr<Transaction>& b) const {
        if (!a || !b) return a > b;
        if (a->start_timestamp != b->start_timestamp) {
            return a->start_timestamp > b->start_timestamp;
        }
        return a->txn_id > b->txn_id;
    }
};

class LocksOfKey {
public:
    LockState state{LockState::None};
    std::priority_queue<std::shared_ptr<Transaction>, std::vector<std::shared_ptr<Transaction>>, TxnPriorityCompare> waiting_for_write_queue;
    std::set<std::shared_ptr<Transaction>, TxnPtrCompare> waiting_for_read_set;
};

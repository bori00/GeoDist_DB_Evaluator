#pragma once

#include <cstdint>
#include <memory>
#include <queue>
#include <set>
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

class LocksOfKey {
public:
    LockState state{LockState::None};
    std::queue<std::shared_ptr<Transaction>> waiting_for_write_queue;
    std::set<std::shared_ptr<Transaction>, TxnPtrCompare> waiting_for_read_set;
};

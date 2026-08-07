#pragma once

#include <algorithm>
#include <memory>
#include <unordered_set>
#include "Transaction.h"

class SSILockData {
public:
    std::unordered_set<std::shared_ptr<Transaction>> readers;
    std::unordered_set<std::shared_ptr<Transaction>> writers;

    SSILockData() = default;

    void cleanupWriters() {
        for (auto it = writers.begin(); it != writers.end(); ) {
            const auto& w = *it;
            if (!w || (w->status != TxnStatus::ACTIVE && w->status != TxnStatus::PREPARED)) {
                it = writers.erase(it);
            } else {
                ++it;
            }
        }
    }

    void cleanupReaders() {
        for (auto it = readers.begin(); it != readers.end(); ) {
            const auto& r = *it;
            if (!r || (r->status != TxnStatus::ACTIVE && r->status != TxnStatus::PREPARED)) {
                it = readers.erase(it);
            } else {
                ++it;
            }
        }
    }
};

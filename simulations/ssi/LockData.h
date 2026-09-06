#pragma once

#include <algorithm>
#include <memory>
#include <unordered_set>
#include "Transaction.h"

class LockData {
public:
    std::unordered_set<std::shared_ptr<Transaction>> readers;
    std::unordered_set<std::shared_ptr<Transaction>> writers;
    /// Commit time of the latest committed writer, for first-committer-wins.
    /// Monotonic, so the latest one alone answers "did anyone commit after my
    /// snapshot?". 0.0 means never written.
    double last_write_timestamp{0.0};

    LockData() = default;

    void cleanupWriters() {
        for (auto it = writers.begin(); it != writers.end(); ) {
            const auto& w = *it;
            if (w->status != TxnStatus::ACTIVE && w->status != TxnStatus::PREPARED) {
                it = writers.erase(it);
            } else {
                ++it;
            }
        }
    }

    void cleanupReaders() {
        for (auto it = readers.begin(); it != readers.end(); ) {
            const auto& r = *it;
            if (r->status != TxnStatus::ACTIVE && r->status != TxnStatus::PREPARED) {
                it = readers.erase(it);
            } else {
                ++it;
            }
        }
    }
};

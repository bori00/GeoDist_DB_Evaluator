#pragma once

#include <algorithm>
#include <memory>
#include <unordered_set>
#include "Transaction.h"

class LockData {
public:
    std::unordered_set<std::shared_ptr<Transaction>> readers_local;
    std::unordered_set<std::shared_ptr<Transaction>> writers_local;
    /// CSN of the latest committed writer, stamped by ConcurrencyController::Commit.
    /// Monotonic, so the latest one alone answers "did anyone commit after my
    /// snapshot?". 0.0 means never written.
    double last_write_timestamp{0.0};

    LockData() = default;

    void cleanupWritersLocal() {
        for (auto it = writers_local.begin(); it != writers_local.end(); ) {
            const auto& w = *it;
            if (w->status == TxnStatus::ABORTED || w->end_timestamp.has_value()) {
                it = writers_local.erase(it);
            } else {
                ++it;
            }
        }
    }

    void cleanupReadersLocal() {
        for (auto it = readers_local.begin(); it != readers_local.end(); ) {
            const auto& r = *it;
            if (r->status == TxnStatus::ABORTED || r->end_timestamp.has_value()) {
                it = readers_local.erase(it);
            } else {
                ++it;
            }
        }
    }
};

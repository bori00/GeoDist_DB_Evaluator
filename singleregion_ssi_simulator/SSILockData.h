#pragma once

#include <algorithm>
#include <memory>
#include <vector>
#include "Transaction.h"

class SSILockData {
public:
    std::vector<std::shared_ptr<Transaction>> readers;
    std::vector<std::shared_ptr<Transaction>> writers;

    SSILockData() = default;

    void cleanupWriters() {
        writers.erase(
            std::remove_if(writers.begin(), writers.end(),
                [](const std::shared_ptr<Transaction>& w) {
                    return !w || (w->status != TxnStatus::ACTIVE && w->status != TxnStatus::PREPARED);
                }),
            writers.end()
        );
    }

    void cleanupReaders() {
        readers.erase(
            std::remove_if(readers.begin(), readers.end(),
                [](const std::shared_ptr<Transaction>& r) {
                    return !r || (r->status != TxnStatus::ACTIVE && r->status != TxnStatus::PREPARED);
                }),
            readers.end()
        );
    }
};

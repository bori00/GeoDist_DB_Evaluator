#pragma once

#include <memory>
#include <vector>

struct Transaction;

class SSILockData {
public:
    std::vector<std::shared_ptr<Transaction>> readers;
    std::vector<std::shared_ptr<Transaction>> writers;

    SSILockData() = default;
};

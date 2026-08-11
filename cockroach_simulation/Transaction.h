#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include <string>
#include <optional>
#include "TxnCategory.h"

using TxnId = uint64_t;

enum class TxnStatus {
    ACTIVE,
    COMMITTED,
    ABORTED
};

struct Transaction {
    TxnId txn_id{0};
    double start_timestamp{0.0}; // HLC read timestamp
    double commit_timestamp{0.0}; // HLC commit timestamp
    TxnStatus status{TxnStatus::ACTIVE};
    
    TxnCategory category;
    uint32_t home_region_id{0};
    
    std::vector<std::string> read_keys;
    std::vector<std::string> write_keys;
    
    int attempt_count{1};
    
    Transaction() = default;
    Transaction(TxnId id, TxnCategory cat, double start_time = 0.0, uint32_t home_region = 0)
        : txn_id(id),
          start_timestamp(start_time),
          commit_timestamp(start_time),
          status(TxnStatus::ACTIVE),
          category(std::move(cat)),
          home_region_id(home_region) {}
};

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "simulations/core/workload/Table.h"

// Not shared: SSI's database carries kMaxAttemptsInDBCount, the number of
// in-DB attempts before a transaction is rejected back to the client. The
// other simulators have no equivalent.
class Database {
public:
    uint32_t kNumRegions;
    uint32_t kMaxAttemptsInDBCount;
    std::map<std::string, Table> kTables;

    Database(uint32_t num_regions, uint32_t max_attempts_in_db, std::map<std::string, Table> tables = {})
        : kNumRegions(num_regions), kMaxAttemptsInDBCount(max_attempts_in_db), kTables(std::move(tables)) {}
};

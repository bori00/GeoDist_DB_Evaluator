#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "Table.h"

class SSIDatabase {
public:
    uint32_t kNumRegions;
    uint32_t kMaxAttemptsInDBCount;
    std::map<std::string, SSITable> kTables;

    SSIDatabase(uint32_t num_regions, uint32_t max_attempts_in_db, std::map<std::string, SSITable> tables = {})
        : kNumRegions(num_regions), kMaxAttemptsInDBCount(max_attempts_in_db), kTables(std::move(tables)) {}
};

using Database = SSIDatabase;

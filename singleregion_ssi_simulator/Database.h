#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "Table.h"

class Database {
public:
    uint32_t kNumRegions;
    uint32_t kMaxRetriesInDBCount;
    std::map<std::string, Table> kTables;

    Database(uint32_t num_regions, uint32_t max_retries_in_db, std::map<std::string, Table> tables = {})
        : kNumRegions(num_regions), kMaxRetriesInDBCount(max_retries_in_db), kTables(std::move(tables)) {}
};

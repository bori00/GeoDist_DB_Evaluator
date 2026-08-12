#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "Table.h"

class Database {
public:
    uint32_t kNumRegions{0};
    std::map<std::string, Table> kTables;

    Database(uint32_t num_regions = 0, std::map<std::string, Table> tables = {})
        : kNumRegions(num_regions), kTables(std::move(tables)) {}
};

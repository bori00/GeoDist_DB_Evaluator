#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "DSQLTable.h"

class DSQLDatabase {
public:
    uint32_t kNumRegions;
    std::map<std::string, DSQLTable> kTables;

    DSQLDatabase(uint32_t num_regions = 0, std::map<std::string, DSQLTable> tables = {})
        : kNumRegions(num_regions), kTables(std::move(tables)) {}
};

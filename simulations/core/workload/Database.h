#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "simulations/core/workload/Table.h"

// The tables and regions a workload runs against. Shared by 2PL, Cockroach,
// DSQL and Sunstorm. SSI keeps its own, since it carries an extra field
// (kMaxAttemptsInDBCount) that the others have no meaning for.

class Database {
public:
    uint32_t kNumRegions{0};
    std::map<std::string, Table> kTables;

    Database(uint32_t num_regions = 0, std::map<std::string, Table> tables = {})
        : kNumRegions(num_regions), kTables(std::move(tables)) {}
};

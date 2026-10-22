#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    uint32_t home_region_id{0};
    bool is_random_home_region{false};
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    explicit TxnCategory(uint32_t home_region = 0,
                         std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {},
                         bool random_home_region = false)
        : home_region_id(home_region),
          is_random_home_region(random_home_region),
          table_data_access_patterns(std::move(access_patterns)) {
        has_reads_ = CountKeys(table_data_access_patterns, true) > 0;
        has_writes_ = CountKeys(table_data_access_patterns, false) > 0;
    }

    bool HasReads() const { return has_reads_; }
    bool HasWrites() const { return has_writes_; }

private:
    bool has_reads_{false};
    bool has_writes_{false};
};

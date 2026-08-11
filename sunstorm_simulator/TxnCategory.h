#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include "TxnTableDataAccessPattern.h"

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
          table_data_access_patterns(std::move(access_patterns)) {}
};

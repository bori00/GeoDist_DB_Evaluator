#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    explicit TxnCategory(std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {})
        : table_data_access_patterns(std::move(access_patterns)) {}
};

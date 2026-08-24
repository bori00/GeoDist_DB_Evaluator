#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    double in_db_success_latency_ms_{0.0};
    double in_db_abort_latency_ms_{0.0};
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    explicit TxnCategory(std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {},
                            double in_db_success_latency_ms = 0.0,
                            double in_db_abort_latency_ms = 0.0)
        : in_db_success_latency_ms_(in_db_success_latency_ms),
          in_db_abort_latency_ms_(in_db_abort_latency_ms),
          table_data_access_patterns(std::move(access_patterns)) {}
};

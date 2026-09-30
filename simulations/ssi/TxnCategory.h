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

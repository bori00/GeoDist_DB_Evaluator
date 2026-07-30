#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    double no_locks_1_latency_ms;
    double read_only_locks_latency_ms;
    double read_write_locks_latency_ms;
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    TxnCategory(double no_locks_1_latency = 0.0,
                double read_only_latency = 0.0,
                double read_write_latency = 0.0,
                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {})
        : no_locks_1_latency_ms(no_locks_1_latency),
          read_only_locks_latency_ms(read_only_latency),
          read_write_locks_latency_ms(read_write_latency),
          table_data_access_patterns(std::move(access_patterns)) {}

    TxnCategory(double read_only_latency,
                double read_write_latency,
                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns)
        : no_locks_1_latency_ms(0.0),
          read_only_locks_latency_ms(read_only_latency),
          read_write_locks_latency_ms(read_write_latency),
          table_data_access_patterns(std::move(access_patterns)) {}
};

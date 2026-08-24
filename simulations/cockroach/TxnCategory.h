#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    double no_contention_phase_1{0.0};
    double read_timestamp_marked{0.0};
    double write_intent_stored{0.0};
    double no_contention_phase_2{0.0};
    double staging_phase_length{0.0};

    uint32_t home_region_id{0};
    bool is_random_home_region{false};
    bool is_read_local{true};
    bool is_write_local{true};

    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    TxnCategory() = default;

    TxnCategory(double no_contention_phase_1,
                double read_timestamp_marked,
                double write_intent_stored,
                double no_contention_phase_2,
                uint32_t home_region,
                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns,
                bool random_home_region,
                bool read_local,
                bool write_local,
                double staging_phase_length = 0.0)
        : no_contention_phase_1(no_contention_phase_1),
          read_timestamp_marked(read_timestamp_marked),
          write_intent_stored(write_intent_stored),
          no_contention_phase_2(no_contention_phase_2),
          staging_phase_length(staging_phase_length),
          home_region_id(home_region),
          is_random_home_region(random_home_region),
          is_read_local(read_local),
          is_write_local(write_local),
          table_data_access_patterns(std::move(access_patterns)) {}

    double GetLockHoldingPhaseLength() const {
        return write_intent_stored + staging_phase_length;
    }
};

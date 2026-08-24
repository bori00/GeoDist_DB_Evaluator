#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    const double pre_commit_decide_latency_ms;
    const double post_commit_latency_ms;
    const double post_abort_latency_ms;
    const double total_abort_latency;
    const std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    TxnCategory(double pre_commit_decide_latency = 0.0,
                    double post_commit_latency = 0.0,
                    double post_abort_latency = 0.0,
                    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {})
        : pre_commit_decide_latency_ms(pre_commit_decide_latency),
          post_commit_latency_ms(post_commit_latency),
          post_abort_latency_ms(post_abort_latency),
          total_abort_latency(pre_commit_decide_latency + post_abort_latency),
          table_data_access_patterns(std::move(access_patterns)) {}

    TxnCategory(const TxnCategory& other)
        : pre_commit_decide_latency_ms(other.pre_commit_decide_latency_ms),
          post_commit_latency_ms(other.post_commit_latency_ms),
          post_abort_latency_ms(other.post_abort_latency_ms),
          total_abort_latency(other.total_abort_latency),
          table_data_access_patterns(other.table_data_access_patterns) {}

    TxnCategory(TxnCategory&& other) noexcept
        : pre_commit_decide_latency_ms(other.pre_commit_decide_latency_ms),
          post_commit_latency_ms(other.post_commit_latency_ms),
          post_abort_latency_ms(other.post_abort_latency_ms),
          total_abort_latency(other.total_abort_latency),
          table_data_access_patterns(std::move(other.table_data_access_patterns)) {}

    TxnCategory& operator=(const TxnCategory& other) {
        if (this != &other) {
            const_cast<double&>(pre_commit_decide_latency_ms) = other.pre_commit_decide_latency_ms;
            const_cast<double&>(post_commit_latency_ms) = other.post_commit_latency_ms;
            const_cast<double&>(post_abort_latency_ms) = other.post_abort_latency_ms;
            const_cast<double&>(total_abort_latency) = other.total_abort_latency;
            const_cast<std::vector<std::shared_ptr<TxnTableDataAccessPattern>>&>(table_data_access_patterns) = other.table_data_access_patterns;
        }
        return *this;
    }

    TxnCategory& operator=(TxnCategory&& other) noexcept {
        if (this != &other) {
            const_cast<double&>(pre_commit_decide_latency_ms) = other.pre_commit_decide_latency_ms;
            const_cast<double&>(post_commit_latency_ms) = other.post_commit_latency_ms;
            const_cast<double&>(post_abort_latency_ms) = other.post_abort_latency_ms;
            const_cast<double&>(total_abort_latency) = other.total_abort_latency;
            const_cast<std::vector<std::shared_ptr<TxnTableDataAccessPattern>>&>(table_data_access_patterns) = std::move(other.table_data_access_patterns);
        }
        return *this;
    }
};

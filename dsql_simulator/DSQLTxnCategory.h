#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "DSQLTxnTableDataAccessPattern.h"

class DSQLTxnCategory {
public:
    const double pre_commit_decide_latency_ms;
    const double post_commit_latency_ms;
    const double post_abort_latency_ms;
    const double reject_latency_ms;
    const std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>> table_data_access_patterns;

    DSQLTxnCategory(double pre_commit_decide_latency = 0.0,
                    double post_commit_latency = 0.0,
                    double post_abort_latency = 0.0,
                    double reject_latency = 0.0,
                    std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>> access_patterns = {})
        : pre_commit_decide_latency_ms(pre_commit_decide_latency),
          post_commit_latency_ms(post_commit_latency),
          post_abort_latency_ms(post_abort_latency),
          reject_latency_ms(pre_commit_decide_latency + reject_latency),
          table_data_access_patterns(std::move(access_patterns)) {}

    DSQLTxnCategory(const DSQLTxnCategory& other)
        : pre_commit_decide_latency_ms(other.pre_commit_decide_latency_ms),
          post_commit_latency_ms(other.post_commit_latency_ms),
          post_abort_latency_ms(other.post_abort_latency_ms),
          reject_latency_ms(other.reject_latency_ms),
          table_data_access_patterns(other.table_data_access_patterns) {}

    DSQLTxnCategory(DSQLTxnCategory&& other) noexcept
        : pre_commit_decide_latency_ms(other.pre_commit_decide_latency_ms),
          post_commit_latency_ms(other.post_commit_latency_ms),
          post_abort_latency_ms(other.post_abort_latency_ms),
          reject_latency_ms(other.reject_latency_ms),
          table_data_access_patterns(std::move(other.table_data_access_patterns)) {}

    DSQLTxnCategory& operator=(const DSQLTxnCategory& other) {
        if (this != &other) {
            const_cast<double&>(pre_commit_decide_latency_ms) = other.pre_commit_decide_latency_ms;
            const_cast<double&>(post_commit_latency_ms) = other.post_commit_latency_ms;
            const_cast<double&>(post_abort_latency_ms) = other.post_abort_latency_ms;
            const_cast<double&>(reject_latency_ms) = other.reject_latency_ms;
            const_cast<std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>>&>(table_data_access_patterns) = other.table_data_access_patterns;
        }
        return *this;
    }

    DSQLTxnCategory& operator=(DSQLTxnCategory&& other) noexcept {
        if (this != &other) {
            const_cast<double&>(pre_commit_decide_latency_ms) = other.pre_commit_decide_latency_ms;
            const_cast<double&>(post_commit_latency_ms) = other.post_commit_latency_ms;
            const_cast<double&>(post_abort_latency_ms) = other.post_abort_latency_ms;
            const_cast<double&>(reject_latency_ms) = other.reject_latency_ms;
            const_cast<std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>>&>(table_data_access_patterns) = std::move(other.table_data_access_patterns);
        }
        return *this;
    }
};

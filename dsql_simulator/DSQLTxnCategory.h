#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "DSQLTxnTableDataAccessPattern.h"

class DSQLTxnCategory {
public:
    double pre_commit_decide_latency_ms;
    double post_commit_latency_ms;
    double post_abort_latency_ms;
    double reject_latency_ms;
    std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>> table_data_access_patterns;

    DSQLTxnCategory(double pre_commit_decide_latency = 0.0,
                    double post_commit_latency = 0.0,
                    double post_abort_latency = 0.0,
                    double reject_latency = 0.0,
                    std::vector<std::shared_ptr<DSQLTxnTableDataAccessPattern>> access_patterns = {})
        : pre_commit_decide_latency_ms(pre_commit_decide_latency),
          post_commit_latency_ms(post_commit_latency),
          post_abort_latency_ms(post_abort_latency),
          reject_latency_ms(reject_latency),
          table_data_access_patterns(std::move(access_patterns)) {}
};

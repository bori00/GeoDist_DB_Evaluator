//
// Created by bori on 6/26/26.
//

#pragma once

#include <vector>

#include "Workload.h"

namespace performance {

class ConcurrentTransactionCountEstimator {
public:
    static std::vector<int> GetNrTransactionsDispatchedInTimespan(Workload workload, int timespan_ms);

    static int GetNrTransactionsDispatchedInTimespan(double txn_per_second, double timespan_ms);
};

}
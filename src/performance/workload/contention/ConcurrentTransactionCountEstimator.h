//
// Created by bori on 6/26/26.
//

#pragma once

#include <vector>

#include "Workload.h"

namespace performance {

class ConcurrentTransactionCountEstimator {
public:
    static std::vector<double> GetNrTransactionsDispatchedInTimespan(Workload workload, int timespan_ms);

    static double GetNrTransactionsDispatchedInTimespan(double txn_per_second, double timespan_ms);
};

}
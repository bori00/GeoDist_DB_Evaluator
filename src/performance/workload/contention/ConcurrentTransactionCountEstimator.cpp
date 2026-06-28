//
// Created by bori on 6/26/26.
//

#include "ConcurrentTransactionCountEstimator.h"

namespace performance {

    std::vector<double> ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(Workload workload, int timespan_ms) {
        std::vector<double> result;
        result.reserve(workload.kTxnTypes.size());
        for (auto& txn_type_and_data : workload.kTxnTypes) {
            result.push_back(GetNrTransactionsDispatchedInTimespan(
                txn_type_and_data.kProportion * workload.kTxnPerSecond,
                timespan_ms));
        }
        return result;
     }
 
    double ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(double txn_per_second, double timespan_ms) {
        return (txn_per_second / 1000.) * timespan_ms;
    }
}
//
// Created by bori on 7/13/26.
//

#include "CockroachWithCCLatencyAndAbortEstimator.h"

namespace performance {

CockroachWithCCLatencyAndAbortEstimator::CockroachWithCCLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      networking_estimator(std::move(db_size), workload) {
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return networking_estimator.GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return networking_estimator.GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> CockroachWithCCLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return networking_estimator.GetAbortRateForTransactionTypes();
}

} // namespace performance

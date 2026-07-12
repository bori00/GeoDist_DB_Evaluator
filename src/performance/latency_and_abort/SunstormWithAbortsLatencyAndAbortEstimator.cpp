//
// Created by bori on 7/12/26.
//

#include "SunstormWithAbortsLatencyAndAbortEstimator.h"

namespace performance {

SunstormWithAbortsLatencyAndAbortEstimator::SunstormWithAbortsLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      underlying_(std::make_unique<SunstormNetworkingOnlyLatencyAndAbortEstimator>(db_size, workload)) {
}

std::vector<std::shared_ptr<Latency>> SunstormWithAbortsLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() {
    return underlying_->GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SunstormWithAbortsLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() {
    return underlying_->GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> SunstormWithAbortsLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return underlying_->GetAbortRateForTransactionTypes();
}

} // namespace performance

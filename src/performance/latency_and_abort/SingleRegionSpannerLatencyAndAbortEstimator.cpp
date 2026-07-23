//
// Created by bori on 7/23/26.
//

#include "SingleRegionSpannerLatencyAndAbortEstimator.h"

namespace performance {

SingleRegionSpannerLatencyAndAbortEstimator::SingleRegionSpannerLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size,
    const Workload& workload,
    const Environment& environment)
    : LatencyAndAbortEstimator(db_size, workload, environment),
      spanner_estimator_(std::make_unique<SpannerWithStallTimeLatencyAndAbortEstimator>(db_size, workload, environment)) {
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return spanner_estimator_->GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return spanner_estimator_->GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return spanner_estimator_->GetAbortRateForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    return spanner_estimator_->GetOverallLatencyForTransactionTypes();
}

} // namespace performance

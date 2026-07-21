#include "SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h"

namespace performance {

SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      base_estimator_(std::make_unique<SingleRegionAuroraDBLatencyAndAbortEstimator>(db_size, workload)) {
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return base_estimator_->GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return base_estimator_->GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return base_estimator_->GetAbortRateForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    return base_estimator_->GetOverallLatencyForTransactionTypes();
}

} // namespace performance
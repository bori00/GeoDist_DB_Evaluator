#pragma once

#include <memory>
#include "LatencyAndAbortEstimator.h"
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"

namespace performance {

class SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator(
        std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes() override;

    const SingleRegionAuroraDBLatencyAndAbortEstimator& GetEstimator() const { return *base_estimator_; }

private:
    std::unique_ptr<SingleRegionAuroraDBLatencyAndAbortEstimator> base_estimator_;
};

} // namespace performance
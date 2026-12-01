#pragma once

#include <memory>
#include <vector>
#include "LatencyAndAbortEstimator.h"
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"

namespace performance {

class SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:

    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator(
        std::shared_ptr<const DBSize> db_size,
        const Workload& workload,
        size_t kMaxInDbAttempts = 3,
        const Environment& environment = kDefaultEnvironment);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes() override;

    size_t GetMaxInDBRetries() const { return kMaxInDbAttempts; }
    const SingleRegionAuroraDBLatencyAndAbortEstimator& GetEstimator() const { return *base_estimator_; }

private:
    const size_t kMaxInDbAttempts;
    std::unique_ptr<SingleRegionAuroraDBLatencyAndAbortEstimator> base_estimator_;
    std::vector<std::shared_ptr<Latency>> total_success_latencies_;
    std::vector<std::shared_ptr<Latency>> total_abort_latencies_;
    std::vector<std::shared_ptr<AbortRate>> total_abort_rates_after_retries_;
    std::vector<std::shared_ptr<Latency>> total_overall_latencies_;
};

} // namespace performance
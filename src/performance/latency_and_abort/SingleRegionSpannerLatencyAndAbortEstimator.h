//
// Created by bori on 7/23/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "SpannerWithStallTimeLatencyAndAbortEstimator.h"
#include <memory>
#include "../workload/config/Environment.h"

namespace performance {

class SingleRegionSpannerLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    SingleRegionSpannerLatencyAndAbortEstimator(
        std::shared_ptr<const DBSize> db_size,
        const Workload& workload,
        const Environment& environment = kDefaultEnvironment);

    virtual ~SingleRegionSpannerLatencyAndAbortEstimator() = default;

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes() override;

    const std::vector<std::shared_ptr<Latency>>& GetSuccessLatenciesInDB() const;

    const std::vector<std::shared_ptr<Latency>>& GetAbortLatenciesInDB() const;

private:
    friend class SingleRegionSpannerLatencyAndAbortEstimatorTest;

    static Workload CreateSingleRegionWorkload(const Workload& workload);

    std::shared_ptr<Latency> ApplyClientNetworkDelay(const std::shared_ptr<Latency>& base_latency) const;

    std::unique_ptr<SpannerWithStallTimeLatencyAndAbortEstimator> spanner_estimator_;
    std::vector<std::shared_ptr<Latency>> success_latencies_in_DB_;
    std::vector<std::shared_ptr<Latency>> abort_latencies_in_DB_;
    std::vector<std::shared_ptr<Latency>> total_success_latencies_;
    std::vector<std::shared_ptr<Latency>> total_abort_latencies_;
};

} // namespace performance

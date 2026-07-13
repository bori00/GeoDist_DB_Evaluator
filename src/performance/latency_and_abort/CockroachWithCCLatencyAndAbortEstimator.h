//
// Created by bori on 7/13/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <memory>
#include <vector>
#include "CockroachNetworkingOnlyLatencyAndAbortEstimator.h"

namespace performance {

namespace cockroach_config {

struct TimestampErrorInterval {
    double error_lower_bound_ms;
    double error_upper_bound_ms;
    double prob_error_in_interval;
};

inline const std::vector<TimestampErrorInterval> kHLCErrorPatterns = {
    {-5.0, 5.0, 0.8},
    {-10.0, -5.0, 0.08},
    {+5, +10, 0.08},
    {-250, -10, 0.02},
{10, 250, 0.02}
};

} // namespace cockroach_config

class CockroachWithCCLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    CockroachWithCCLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;
    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;
    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

private:
    CockroachNetworkingOnlyLatencyAndAbortEstimator networking_estimator;
};

} // namespace performance

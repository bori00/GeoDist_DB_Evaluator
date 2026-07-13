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

//
// Created by bori on 7/12/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "SunstormNetworkingOnlyLatencyAndAbortEstimator.h"
#include <memory>
#include <vector>

namespace performance {

class SunstormWithAbortsLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    SunstormWithAbortsLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() override;
    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() override;
    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() override;

    std::vector<double> GetProbAbortDueToInvalidReadSnapshot() const;

    std::vector<double> GetProbAbortDueToMRTxnSIRules();

    std::vector<double> GetProbAbortDueToPorstgreSQLSIRules();

    double CalculateProbInRWConflict(size_t txn_idx) const;
    std::vector<double> CalculateProbInRWConflictForAllTxnTypes() const;

private:
    std::unique_ptr<SunstormNetworkingOnlyLatencyAndAbortEstimator> underlying_;
};

}

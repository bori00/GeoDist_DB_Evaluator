#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/config/TxnDataAccessPattern.h"

namespace performance {

SingleRegionAuroraDBLatencyAndAbortEstimator::SingleRegionAuroraDBLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(std::move(db_size), workload) {
    
    int k = kDBSize ? kDBSize->kRegionCount : 1;
    if (k < 1) k = 1;

    success_latencies_in_DB_.reserve(workload.kTxnTypes.size());
    total_success_latencies_.reserve(workload.kTxnTypes.size());
    abort_latencies_.reserve(workload.kTxnTypes.size());
    abort_rates_.reserve(workload.kTxnTypes.size());

    for (const auto& txn_type_data : workload.kTxnTypes) {
        const auto& txn_type = txn_type_data.kTxnType;
        
        double success_latency_in_DB_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalReadKeyCount() > 0) {
            success_latency_in_DB_ms += environment::kInRegionTxnReadTimeMs;
        }
        success_latency_in_DB_ms += environment::kComputeTimeMs;
        if (txn_type.kTxnDataAccessPattern->GetTotalWriteKeyCount() > 0) {
            success_latency_in_DB_ms += environment::kInRegionTxnWriteTimeMs;
        }
        
        success_latencies_in_DB_.push_back(std::make_shared<ConstantLatency>(success_latency_in_DB_ms));

        // Calculate total success latency distribution
        std::vector<ValueAndProb<double>> success_dist;
        if (k == 1) {
            success_dist.emplace_back(success_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            success_dist.emplace_back(success_latency_in_DB_ms, p_local);
            success_dist.emplace_back(success_latency_in_DB_ms + environment::kWRTTMs, p_remote);
        }
        auto total_success_latency = std::make_shared<DistributionOfLatency>(success_dist);
        total_success_latencies_.push_back(total_success_latency);

        // Calculate abort latency in DB (does not include write time)
        double abort_latency_in_DB_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalReadKeyCount() > 0) {
            abort_latency_in_DB_ms += environment::kInRegionTxnReadTimeMs;
        }
        abort_latency_in_DB_ms += environment::kComputeTimeMs;

        // Calculate total abort latency distribution
        std::vector<ValueAndProb<double>> abort_dist;
        if (k == 1) {
            abort_dist.emplace_back(abort_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            abort_dist.emplace_back(abort_latency_in_DB_ms, p_local);
            abort_dist.emplace_back(abort_latency_in_DB_ms + environment::kWRTTMs, p_remote);
        }
        auto total_abort_latency = std::make_shared<DistributionOfLatency>(abort_dist);
        abort_latencies_.push_back(total_abort_latency);
        abort_rates_.push_back(std::make_shared<AbortRate>(0.0));
    }
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() {
    return total_success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() {
    return abort_latencies_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return abort_rates_;
}

const std::vector<std::shared_ptr<Latency>>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatenciesInDB() const {
    return success_latencies_in_DB_;
}

} // namespace performance

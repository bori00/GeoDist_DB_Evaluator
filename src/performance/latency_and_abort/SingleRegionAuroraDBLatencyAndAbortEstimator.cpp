#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/config/TxnDataAccessPattern.h"

namespace performance {

SingleRegionAuroraDBLatencyAndAbortEstimator::SingleRegionAuroraDBLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(std::move(db_size), workload) {
    
    success_latencies_.reserve(workload.kTxnTypes.size());
    abort_latencies_.reserve(workload.kTxnTypes.size());
    abort_rates_.reserve(workload.kTxnTypes.size());

    for (const auto& txn_type_data : workload.kTxnTypes) {
        const auto& txn_type = txn_type_data.kTxnType;
        
        double success_latency_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalReadKeyCount() > 0) {
            success_latency_ms += environment::kInRegionTxnReadTimeMs;
        }
        success_latency_ms += environment::kComputeTimeMs;
        if (txn_type.kTxnDataAccessPattern->GetTotalWriteKeyCount() > 0) {
            success_latency_ms += environment::kInRegionTxnWriteTimeMs;
        }
        
        success_latencies_.push_back(std::make_shared<ConstantLatency>(success_latency_ms));
        abort_latencies_.push_back(std::make_shared<ConstantLatency>(success_latency_ms));
        abort_rates_.push_back(std::make_shared<AbortRate>(0.0));
    }
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() {
    return success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() {
    return abort_latencies_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return abort_rates_;
}

} // namespace performance

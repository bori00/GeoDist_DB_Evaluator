//
// Created by bori on 7/10/26.
//

#include "SunstormLatencyAndAbortEstimator.h"
#include <stdexcept>

namespace performance {

SunstormLatencyCategory::SunstormLatencyCategory(const TxnType& txn_type)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      replication(txn_type.kTxnGeoCategory.kDataReplication),
      access_type(txn_type.GetAccessType()) {
    if (replication == TransactionDataReplication::MRR) {
        throw std::invalid_argument("MRR is not supported by Sunstorm");
    }
}

bool SunstormLatencyCategory::Matches(const TxnType& txn_type) const {
    SunstormLatencyCategory temp(txn_type);
    return *this == temp;
}

void SunstormLatencyCategory::CalculateLatencies() const {
    double read_time = (access_type == TxnAccessType::WO) ? 0.0 : environment::kInRegionTxnReadTimeMs;
    double compute_time = environment::kComputeTimeMs;
    double write_time = (access_type == TxnAccessType::RO) ? 0.0 : environment::kInRegionTxnWriteTimeMs;

    double success_latency_ms = 0.0;
    double abort_latency_ms = 0.0;

    if (distribution.write_value == TxnDataDistribution::SR && locality == TransactionLocality(TransactionLocality::Home)) {
        success_latency_ms = read_time + compute_time + write_time;
        abort_latency_ms = read_time + compute_time;
    } else {
        success_latency_ms = read_time + compute_time + write_time + environment::kWRTTMs;
        abort_latency_ms = read_time + compute_time + environment::kWRTTMs;
    }

    overlap_time_ms = read_time + compute_time;

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

SunstormLatencyAndAbortEstimator::SunstormLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : CachingCategoricalLatencyAndAbortEstimator<SunstormLatencyCategory>(std::move(db_size), workload) {
    PopulateCache();
    abort_rates_.reserve(workload.kTxnTypes.size());
    for (size_t i = 0; i < workload.kTxnTypes.size(); ++i) {
        abort_rates_.push_back(std::make_shared<AbortRate>(0.0));
    }
}

std::vector<std::shared_ptr<AbortRate>> SunstormLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return abort_rates_;
}

}
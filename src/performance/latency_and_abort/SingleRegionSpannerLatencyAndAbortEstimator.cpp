//
// Created by bori on 7/23/26.
//

#include "SingleRegionSpannerLatencyAndAbortEstimator.h"
#include "latency_utils.h"

namespace performance {

Workload SingleRegionSpannerLatencyAndAbortEstimator::CreateSingleRegionWorkload(const Workload& workload) {
    std::vector<TxnTypeAndData> new_txn_types;
    new_txn_types.reserve(workload.kTxnTypes.size());

    for (const auto& txn_type_data : workload.kTxnTypes) {
        const auto& orig_txn = txn_type_data.kTxnType;
        TxnGeoCategory new_geo(
            TxnDataDistribution(TxnDataDistribution::SR),
            TransactionLocality(TransactionLocality::Home),
            orig_txn.kTxnGeoCategory.kDataReplication
        );

        if (orig_txn.kInjectedAccessType.has_value()) {
            TxnType new_txn(new_geo, *orig_txn.kInjectedAccessType, orig_txn.kName);
            new_txn_types.push_back({new_txn, txn_type_data.kProportion});
        } else {
            TxnType new_txn(new_geo, orig_txn.kTxnDataAccessPattern, orig_txn.kName);
            new_txn_types.push_back({new_txn, txn_type_data.kProportion});
        }
    }

    if (workload.kInjectedConflictMatrix.has_value()) {
        return Workload(workload.kTxnPerSecond, new_txn_types, *workload.kInjectedConflictMatrix);
    }
    return Workload(workload.kTxnPerSecond, new_txn_types);
}

SingleRegionSpannerLatencyAndAbortEstimator::SingleRegionSpannerLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size,
    const Workload& workload,
    const Environment& environment)
    : LatencyAndAbortEstimator(db_size, workload, environment),
      spanner_estimator_(std::make_unique<SpannerWithStallTimeLatencyAndAbortEstimator>(db_size, CreateSingleRegionWorkload(workload), environment)) {
    
    success_latencies_in_DB_ = spanner_estimator_->GetSuccessLatencyForTransactionTypes();
    abort_latencies_in_DB_ = spanner_estimator_->GetAbortLatencyForTransactionTypes();

    total_success_latencies_.reserve(success_latencies_in_DB_.size());
    for (const auto& base_lat : success_latencies_in_DB_) {
        total_success_latencies_.push_back(ApplyClientNetworkDelay(base_lat));
    }

    total_abort_latencies_.reserve(abort_latencies_in_DB_.size());
    for (const auto& base_lat : abort_latencies_in_DB_) {
        total_abort_latencies_.push_back(ApplyClientNetworkDelay(base_lat));
    }
}

std::shared_ptr<Latency> SingleRegionSpannerLatencyAndAbortEstimator::ApplyClientNetworkDelay(const std::shared_ptr<Latency>& base_latency) const {
    if (!base_latency) return nullptr;

    int k = kDBSize->kRegionCount;
    if (k <= 1) {
        return base_latency;
    }

    double p_local = 1.0 / static_cast<double>(k);
    double p_remote = 1.0 - p_local;

    DistributionOfLatency local_dist(base_latency->GetDistribution());
    DistributionOfLatency remote_dist = local_dist.Shift(kEnvironment.kWRTTMs);

    std::vector<ValueAndProb<DistributionOfLatency>> weighted_dists = {
        {local_dist, p_local},
        {remote_dist, p_remote}
    };

    return std::make_shared<DistributionOfLatency>(utils::UnifyLatencyDistributions(weighted_dists));
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return total_success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return total_abort_latencies_;
}

const std::vector<std::shared_ptr<Latency>>& SingleRegionSpannerLatencyAndAbortEstimator::GetSuccessLatenciesInDB() const {
    return success_latencies_in_DB_;
}

const std::vector<std::shared_ptr<Latency>>& SingleRegionSpannerLatencyAndAbortEstimator::GetAbortLatenciesInDB() const {
    return abort_latencies_in_DB_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return spanner_estimator_->GetAbortRateForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    return spanner_estimator_->GetOverallLatencyForTransactionTypes();
}

} // namespace performance

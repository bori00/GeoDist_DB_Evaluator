//
// Created by bori on 7/23/26.
//

#include "SingleRegionSpannerLatencyAndAbortEstimator.h"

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
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return spanner_estimator_->GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return spanner_estimator_->GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionSpannerLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return spanner_estimator_->GetAbortRateForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SingleRegionSpannerLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    return spanner_estimator_->GetOverallLatencyForTransactionTypes();
}

} // namespace performance

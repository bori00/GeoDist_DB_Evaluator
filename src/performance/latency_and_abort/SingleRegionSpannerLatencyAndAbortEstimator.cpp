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
      networking_estimator_(db_size, CreateSingleRegionWorkload(workload), environment),
      spanner_estimator_(std::make_unique<SpannerWithCCLatencyAndAbortEstimator>(db_size, CreateSingleRegionWorkload(workload), environment)) {
    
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
    int k = kDBSize->kRegionCount;

    auto abort_rates = spanner_estimator_->GetAbortRateForTransactionTypes();
    size_t num_txns = kWorkload.kTxnTypes.size();

    std::vector<std::shared_ptr<Latency>> overall_latencies;
    overall_latencies.reserve(num_txns);

    for (size_t i = 0; i < num_txns; ++i) {
        const auto& local_success = success_latencies_in_DB_[i];
        const auto& local_abort = abort_latencies_in_DB_[i];
        const auto& abort_rate = abort_rates[i];

        if (k <= 1) {
            auto overall_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
                local_success, local_abort, abort_rate);
            overall_latencies.push_back(std::make_shared<DistributionOfLatency>(overall_dist));
        } else {
            // Local transaction scenario (prob 1/k)
            DistributionOfLatency local_overall = utils::CalculateExpectedTotalRuntimeWithRetries(
                local_success, local_abort, abort_rate);

            // Remote transaction scenario (prob (k-1)/k)
            DistributionOfLatency remote_success_dist = DistributionOfLatency(local_success->GetDistribution()).Shift(kEnvironment.kWRTTMs);
            DistributionOfLatency remote_abort_dist = DistributionOfLatency(local_abort->GetDistribution()).Shift(kEnvironment.kWRTTMs);

            auto remote_success = std::make_shared<DistributionOfLatency>(remote_success_dist);
            auto remote_abort = std::make_shared<DistributionOfLatency>(remote_abort_dist);

            DistributionOfLatency remote_overall = utils::CalculateExpectedTotalRuntimeWithRetries(
                remote_success, remote_abort, abort_rate);

            double p_local = 1.0 / static_cast<double>(k);
            double p_remote = 1.0 - p_local;

            std::vector<ValueAndProb<DistributionOfLatency>> weighted_overall = {
                {local_overall, p_local},
                {remote_overall, p_remote}
            };

            overall_latencies.push_back(std::make_shared<DistributionOfLatency>(
                utils::UnifyLatencyDistributions(weighted_overall)));
        }
    }

    return overall_latencies;
}

SpannerPhaseLatencies SingleRegionSpannerLatencyAndAbortEstimator::GetPhaseLatencies(const TxnType& txn_type) const {
    TxnGeoCategory new_geo(
        TxnDataDistribution(TxnDataDistribution::SR),
        TransactionLocality(TransactionLocality::Home),
        txn_type.kTxnGeoCategory.kDataReplication
    );

    TxnType new_txn = txn_type.kInjectedAccessType.has_value()
        ? TxnType(new_geo, *txn_type.kInjectedAccessType, txn_type.kName)
        : TxnType(new_geo, txn_type.kTxnDataAccessPattern, txn_type.kName);

    return networking_estimator_.GetPhaseLatencies(new_txn);
}

std::vector<double> SingleRegionSpannerLatencyAndAbortEstimator::GetPhaseLatenciesForTxn(const TxnType& txn_type) const {
    SpannerPhaseLatencies phases = GetPhaseLatencies(txn_type);
    // Same trailing phase as SpannerNetworkingOnly, so consumers read min_time_since_t_latest from
    // the same slot for either model. A single-region deployment commits locally, so nothing has
    // necessarily elapsed since t_latest was taken and the constant is 0.
    return {phases.no_locks_phase_1, phases.only_read_locks, phases.read_write_locks, phases.no_locks_phase_2,
            0.0};
}

} // namespace performance

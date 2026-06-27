//
// Created by bori on 6/26/26.
//

#include "DSQLLatencyEstimator.h"
#include <stdexcept>

namespace performance {

DSQLLatencyEstimator::DSQLLatencyEstimator(const DBSize& db_size, const Workload& workload)
    : LatencyEstimator(db_size, workload) {}

std::vector<std::shared_ptr<Latency>> DSQLLatencyEstimator::GetSuccessLatencyForTransactionTypes() {
    std::map<DSQLLatencyCategory, std::shared_ptr<Latency>> cached_latencies;

    // 1. Identify distinct categories and compute their latency
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType.kTxnGeoCategory);
        if (cached_latencies.find(relevant_geo) == cached_latencies.end()) {
            cached_latencies[relevant_geo] = ComputeSuccessLatency(relevant_geo);
        }
    }

    // 2. Map the cached latencies back to all workload transaction types
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType.kTxnGeoCategory);
        results.push_back(cached_latencies[relevant_geo]);
    }

    return results;
}

std::vector<std::shared_ptr<Latency>> DSQLLatencyEstimator::GetAbortLatencyForTransactionTypes() {
    std::map<DSQLLatencyCategory, std::shared_ptr<Latency>> cached_latencies;

    // 1. Identify distinct categories and compute their latency
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType.kTxnGeoCategory);
        if (cached_latencies.find(relevant_geo) == cached_latencies.end()) {
            cached_latencies[relevant_geo] = ComputeAbortLatency(relevant_geo);
        }
    }

    // 2. Map the cached latencies back to all workload transaction types
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType.kTxnGeoCategory);
        results.push_back(cached_latencies[relevant_geo]);
    }

    return results;
}

DSQLLatencyCategory::DSQLLatencyCategory(const TxnGeoCategory& geo)
    : distribution(geo.kDistribution),
      locality(geo.kLocality),
      base_read_time_ms(environment::kInRegionTxnReadTimeMs),
      compute_time_ms(environment::kComputeTimeMs) {

    if (distribution == TxnDataDistribution(TxnDataDistribution::SR) && locality == TransactionLocality(TransactionLocality::Home)) {
        t_adjudicator_decide_wrtt_count = 0.0;
        t_adjudicator_aggregate_wrtt_count = 0.0;
        t_durable_wrtt_count = 1.0;
        t_ack_wrtt_count = 0.0;
        t_reject_wrtt_count = 0.0;
    } else if (distribution == TxnDataDistribution(TxnDataDistribution::MR) && locality == TransactionLocality(TransactionLocality::Home)) {
        t_adjudicator_decide_wrtt_count = 0.5;
        t_adjudicator_aggregate_wrtt_count = 0.5;
        t_durable_wrtt_count = 1.0;
        t_ack_wrtt_count = 0.0;
        t_reject_wrtt_count = 0.0;
    } else if (distribution == TxnDataDistribution(TxnDataDistribution::SR) && locality == TransactionLocality(TransactionLocality::Remote)) {
        t_adjudicator_decide_wrtt_count = 0.5;
        t_adjudicator_aggregate_wrtt_count = 0.0;
        t_durable_wrtt_count = 1.0;
        t_ack_wrtt_count = 0.5;
        t_reject_wrtt_count = 0.5;
    } else if (distribution == TxnDataDistribution(TxnDataDistribution::MR) && locality == TransactionLocality(TransactionLocality::Remote)) {
        t_adjudicator_decide_wrtt_count = 0.5;
        t_adjudicator_aggregate_wrtt_count = 0.5;
        t_durable_wrtt_count = 1.0;
        t_ack_wrtt_count = 0.5;
        t_reject_wrtt_count = 0.5;
    } else {
        throw std::invalid_argument("Unknown transaction category combination");
    }

    CalculateLatencies();
}

void DSQLLatencyCategory::CalculateLatencies() const {
    success_latency_ms = base_read_time_ms + compute_time_ms +
        (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
         t_durable_wrtt_count + t_ack_wrtt_count) * environment::kWRTTMs;

    abort_latency_ms = base_read_time_ms + compute_time_ms +
        (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
         t_reject_wrtt_count) * environment::kWRTTMs;

    overlap_time_ms = base_read_time_ms + compute_time_ms +
        (t_adjudicator_decide_wrtt_count * environment::kWRTTMs);
}

double DSQLLatencyCategory::GetAbortProbability(double prob_ww_conflict, int txn_per_second) const {
    double overlap_time_seconds = overlap_time_ms / 1000.0;
    double prob_abort = 1.0 - std::pow(1.0 - prob_ww_conflict, overlap_time_seconds * txn_per_second);
    return prob_abort;
}

std::shared_ptr<Latency> DSQLLatencyEstimator::ComputeSuccessLatency(const DSQLLatencyCategory& category) {
    return std::make_shared<ConstantLatency>(category.success_latency_ms);
}

std::shared_ptr<Latency> DSQLLatencyEstimator::ComputeAbortLatency(const DSQLLatencyCategory& category) {
    return std::make_shared<ConstantLatency>(category.abort_latency_ms);
}

}
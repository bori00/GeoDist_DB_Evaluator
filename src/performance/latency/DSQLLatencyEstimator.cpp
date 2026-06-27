//
// Created by bori on 6/26/26.
//

#include "DSQLLatencyEstimator.h"
#include <stdexcept>
#include "../workload/config/TxnDataAccessPattern.h"

namespace performance {

DSQLLatencyEstimator::DSQLLatencyEstimator(const DBSize& db_size, const Workload& workload)
    : LatencyEstimator(db_size, workload) {
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory category(txn_type_data.kTxnType);
        category.CalculateLatencies();
        categories_cache.insert(category);
    }
}

std::vector<std::shared_ptr<Latency>> DSQLLatencyEstimator::GetSuccessLatencyForTransactionTypes() {
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType);
        auto it = categories_cache.find(relevant_geo);
        if (it != categories_cache.end()) {
            results.push_back(it->success_latency_ptr);
        } else {
            throw std::invalid_argument("Transaction category not found in cache");
        }
    }
    return results;
}

std::vector<std::shared_ptr<Latency>> DSQLLatencyEstimator::GetAbortLatencyForTransactionTypes() {
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        DSQLLatencyCategory relevant_geo(txn_type_data.kTxnType);
        auto it = categories_cache.find(relevant_geo);
        if (it != categories_cache.end()) {
            results.push_back(it->abort_latency_ptr);
        } else {
            throw std::invalid_argument("Transaction category not found in cache");
        }
    }
    return results;
}

DSQLLatencyCategory::DSQLLatencyCategory(const TxnType& txn_type)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      access_type(txn_type.kTxnDataAccessPattern->kAccessType) {
}

bool DSQLLatencyCategory::Matches(const TxnType& txn_type) const {
    DSQLLatencyCategory temp(txn_type);
    return *this == temp;
}

void DSQLLatencyCategory::CalculateLatencies() const {
    double base_read_time_ms = environment::kInRegionTxnReadTimeMs;
    double compute_time_ms = environment::kComputeTimeMs;

    if (access_type == TxnAccessType::RO) {
        success_latency_ms = base_read_time_ms + compute_time_ms;
        abort_latency_ms = 0.0;
        overlap_time_ms = 0.0;
    } else {
        double t_adjudicator_decide_wrtt_count = 0.0;
        double t_adjudicator_aggregate_wrtt_count = 0.0;
        double t_durable_wrtt_count = 0.0;
        double t_ack_wrtt_count = 0.0;
        double t_reject_wrtt_count = 0.0;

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

        success_latency_ms = base_read_time_ms + compute_time_ms +
            (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
             t_durable_wrtt_count + t_ack_wrtt_count) * environment::kWRTTMs;

        abort_latency_ms = base_read_time_ms + compute_time_ms +
            (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
             t_reject_wrtt_count) * environment::kWRTTMs;

        overlap_time_ms = base_read_time_ms + compute_time_ms +
            (t_adjudicator_decide_wrtt_count * environment::kWRTTMs);
    }

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

double DSQLLatencyCategory::GetAbortProbability(double prob_ww_conflict, double txn_per_second) const {
    double prob_abort;
    if (access_type == TxnAccessType::RO) {
        prob_abort = 0.0;
    } else {
        double overlap_time_seconds = overlap_time_ms / 1000.0;
        prob_abort = 1.0 - std::pow(1.0 - prob_ww_conflict, overlap_time_seconds * txn_per_second);
    }
    return prob_abort;
}

std::shared_ptr<Latency> DSQLLatencyEstimator::ComputeSuccessLatency(const DSQLLatencyCategory& category) {
    return std::make_shared<ConstantLatency>(category.success_latency_ms);
}

std::shared_ptr<Latency> DSQLLatencyEstimator::ComputeAbortLatency(const DSQLLatencyCategory& category) {
    return std::make_shared<ConstantLatency>(category.abort_latency_ms);
}

}
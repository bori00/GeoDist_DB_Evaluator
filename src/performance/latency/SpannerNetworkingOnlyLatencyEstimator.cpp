//
// Created by bori on 6/27/26.
//

#include "SpannerNetworkingOnlyLatencyEstimator.h"
#include <stdexcept>
#include <tuple>

namespace performance {



SpannerNetworkingOnlyLatencyCategory::SpannerNetworkingOnlyLatencyCategory(const TxnType& txn_type)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      replication(txn_type.kTxnGeoCategory.kDataReplication),
      access_type(txn_type.kTxnDataAccessPattern->kAccessType) {
}

bool SpannerNetworkingOnlyLatencyCategory::Matches(const TxnType& txn_type) const {
    SpannerNetworkingOnlyLatencyCategory temp(txn_type);
    return *this == temp;
}

void SpannerNetworkingOnlyLatencyCategory::CalculateLatencies() const {
    if (access_type == TxnAccessType::RO) {
        double wrtt_count = 0.0;
        if (locality == TransactionLocality(TransactionLocality::Home)) {
            wrtt_count = 0.0;
        } else if (locality == TransactionLocality(TransactionLocality::Remote)) {
            wrtt_count = 1.0;
        } else {
            throw std::invalid_argument("Unknown TransactionLocality");
        }
        success_latency_ms = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + wrtt_count * environment::kWRTTMs;
        abort_latency_ms = 0.0;
        overlap_time_ms = 0.0;
    } else {
        SpannerGeoKey key{replication, distribution, locality};
        auto it = kSpannerPhaseLatenciesMap.find(key);
        if (it == kSpannerPhaseLatenciesMap.end()) {
            throw std::invalid_argument("Unknown transaction category combination");
        }

        double no_locks_phase_1 = (it->second.no_locks_phase_1 == 0.0) ?
            environment::kInRegionTxnReadTimeMs
            : it->second.no_locks_phase_1 * environment::kWRTTMs;
        double only_read_locks = it->second.only_read_locks * environment::kWRTTMs + environment::kComputeTimeMs;
        double read_write_locks = (it->second.read_write_locks == 0.0) ?
            environment::kInRegionTxnWriteTimeMs
            : it->second.read_write_locks * environment::kWRTTMs;
        double no_locks_phase_2 = it->second.no_locks_phase_2 * environment::kWRTTMs;

        double total_latency_wrtts = no_locks_phase_1 + only_read_locks + read_write_locks + no_locks_phase_2;

        success_latency_ms = total_latency_wrtts;
        // TODO(bori00): abort latency modelling
        abort_latency_ms = total_latency_wrtts;
        // TODO(bori00): remove overlap time
        overlap_time_ms = total_latency_wrtts;
    }

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

double SpannerNetworkingOnlyLatencyCategory::GetAbortProbability(double prob_ww_conflict, double txn_per_second) const {
    if (access_type == TxnAccessType::RO) {
        return 0.0;
    }
    double overlap_time_seconds = overlap_time_ms / 1000.0;
    double abort_rate = 1.0 - std::pow(1.0 - prob_ww_conflict, overlap_time_seconds * txn_per_second);
    return abort_rate;
}

SpannerNetworkingOnlyLatencyEstimator::SpannerNetworkingOnlyLatencyEstimator(const DBSize& db_size, const Workload& workload)
    : LatencyEstimator(db_size, workload) {
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        SpannerNetworkingOnlyLatencyCategory category(txn_type_data.kTxnType);
        category.CalculateLatencies();
        categories_cache.insert(category);
    }
}

std::vector<std::shared_ptr<Latency>> SpannerNetworkingOnlyLatencyEstimator::GetSuccessLatencyForTransactionTypes() {
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        SpannerNetworkingOnlyLatencyCategory relevant_geo(txn_type_data.kTxnType);
        auto it = categories_cache.find(relevant_geo);
        if (it != categories_cache.end()) {
            results.push_back(it->success_latency_ptr);
        } else {
            throw std::invalid_argument("Transaction category not found in cache");
        }
    }
    return results;
}

std::vector<std::shared_ptr<Latency>> SpannerNetworkingOnlyLatencyEstimator::GetAbortLatencyForTransactionTypes() {
    std::vector<std::shared_ptr<Latency>> results;
    results.reserve(kWorkload.kTxnTypes.size());
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        SpannerNetworkingOnlyLatencyCategory relevant_geo(txn_type_data.kTxnType);
        auto it = categories_cache.find(relevant_geo);
        if (it != categories_cache.end()) {
            results.push_back(it->abort_latency_ptr);
        } else {
            throw std::invalid_argument("Transaction category not found in cache");
        }
    }
    return results;
}

}

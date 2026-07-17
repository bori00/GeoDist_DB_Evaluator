//
// Created by bori on 7/13/26.
//

#include "CockroachNetworkingOnlyLatencyAndAbortEstimator.h"
#include <stdexcept>

namespace performance {

CockroachNetworkingOnlyLatencyCategory::CockroachNetworkingOnlyLatencyCategory(const TxnType& txn_type)
    : access_type(txn_type.GetAccessType()) {
    bool read_is_local = (txn_type.kTxnGeoCategory.kDistribution.read_value == TxnDataDistribution::SR &&
                          txn_type.kTxnGeoCategory.kLocality == TransactionLocality::Home);
    read_locality = read_is_local ? CockroachLocality::Local : CockroachLocality::Remote;

    bool write_is_local = (txn_type.kTxnGeoCategory.kDistribution.write_value == TxnDataDistribution::SR &&
                           txn_type.kTxnGeoCategory.kLocality == TransactionLocality::Home);
    write_locality = write_is_local ? CockroachLocality::Local : CockroachLocality::Remote;

    replication = txn_type.kTxnGeoCategory.kDataReplication;
}

bool CockroachNetworkingOnlyLatencyCategory::Matches(const TxnType& txn_type) const {
    CockroachNetworkingOnlyLatencyCategory temp(txn_type);
    return *this == temp;
}

void CockroachNetworkingOnlyLatencyCategory::CalculateLatencies() const {
    double success_latency_ms = 0.0;
    double abort_latency_ms = 0.0;

    if (access_type == TxnAccessType::RO) {
        double wrtt_count = 0.0;
        double pre_write_mark_wrtt_count = 0.0;
        if (read_locality == CockroachLocality::Local) {
            wrtt_count = 0.0;
            pre_write_mark_wrtt_count = 0.0;
        } else {
            wrtt_count = 1.0;
            pre_write_mark_wrtt_count = 0.5;
        }
        success_latency_ms = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + wrtt_count * environment::kWRTTMs;
        abort_latency_ms = 0.0;

        no_contention_phase_1_ms = environment::kInRegionTxnReadTimeMs + pre_write_mark_wrtt_count * environment::kWRTTMs;
        read_timestamp_marked_ms = success_latency_ms - no_contention_phase_1_ms;
        write_intent_stored_ms = 0.0;
        no_contention_phase_2_ms = 0.0;
    } else {
        CockroachGeoKey key{read_locality, write_locality, replication};
        auto it = kCockroachPhaseLatenciesMap.find(key);
        if (it == kCockroachPhaseLatenciesMap.end()) {
            throw std::invalid_argument("Unknown transaction category combination");
        }

        double no_contention_phase_1 = (it->second.no_contention_phase_1 == 0.0) ?
            environment::kInRegionTxnReadTimeMs
            : it->second.no_contention_phase_1 * environment::kWRTTMs;
        double read_timestamp_marked = it->second.read_timestamp_marked * environment::kWRTTMs + environment::kComputeTimeMs;
        double write_intent_stored = (it->second.write_intent_stored == 0.0) ?
            environment::kInRegionTxnWriteTimeMs
            : it->second.write_intent_stored * environment::kWRTTMs;
        double no_contention_phase_2 = it->second.no_contention_phase_2 * environment::kWRTTMs;

        double total_latency = no_contention_phase_1 + read_timestamp_marked + write_intent_stored + no_contention_phase_2;

        success_latency_ms = total_latency;
        abort_latency_ms = total_latency;

        no_contention_phase_1_ms = no_contention_phase_1;
        read_timestamp_marked_ms = read_timestamp_marked;
        write_intent_stored_ms = write_intent_stored;
        no_contention_phase_2_ms = no_contention_phase_2;
    }

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

CockroachNetworkingOnlyLatencyAndAbortEstimator::CockroachNetworkingOnlyLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : CachingCategoricalLatencyAndAbortEstimator<CockroachNetworkingOnlyLatencyCategory>(std::move(db_size), workload) {
    PopulateCache();
    abort_rates_.reserve(workload.kTxnTypes.size());
    for (size_t i = 0; i < workload.kTxnTypes.size(); ++i) {
        abort_rates_.push_back(std::make_shared<AbortRate>(0.0));
    }
}

CockroachPhaseLatencies CockroachNetworkingOnlyLatencyAndAbortEstimator::GetPhaseLatencies(const TxnType& txn_type) const {
    CockroachNetworkingOnlyLatencyCategory cat(txn_type);
    auto it = categories_cache.find(cat);
    if (it != categories_cache.end()) {
        return {
            it->no_contention_phase_1_ms,
            it->read_timestamp_marked_ms,
            it->write_intent_stored_ms,
            it->no_contention_phase_2_ms
        };
    }
    throw std::invalid_argument("Unknown transaction category combination");
}

std::vector<std::shared_ptr<AbortRate>> CockroachNetworkingOnlyLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates_;
}

} // namespace performance

//
// Created by bori on 6/27/26.
//

#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include <stdexcept>
#include <tuple>

namespace performance {



SpannerNetworkingOnlyLatencyCategory::SpannerNetworkingOnlyLatencyCategory(const TxnType& txn_type, const Environment& env)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      replication(txn_type.kTxnGeoCategory.kDataReplication),
      access_type(txn_type.GetAccessType()),
      env(env) {
}

bool SpannerNetworkingOnlyLatencyCategory::Matches(const TxnType& txn_type) const {
    SpannerNetworkingOnlyLatencyCategory temp(txn_type, env);
    return *this == temp;
}

void SpannerNetworkingOnlyLatencyCategory::CalculateLatencies() const {
    double success_latency_ms = 0.0;
    double abort_latency_ms = 0.0;

    if (access_type == TxnAccessType::RO) {
        double wrtt_count = 0.0;
        if (locality == TransactionLocality(TransactionLocality::Home)) {
            wrtt_count = 0.0;
        } else if (locality == TransactionLocality(TransactionLocality::Remote)) {
            wrtt_count = 1.0;
        } else {
            throw std::invalid_argument("Unknown TransactionLocality");
        }
        success_latency_ms = env.kInRegionTxnReadTimeMs + env.kComputeTimeMs + wrtt_count * env.kWRTTMs;
        abort_latency_ms = 0.0;

        no_locks_phase_1_ms = success_latency_ms;
        only_read_locks_ms = 0.0;
        read_write_locks_ms = 0.0;
        no_locks_phase_2_ms = 0.0;
    } else {
        SpannerGeoKey key{replication, distribution.read_value, distribution.write_value, locality};
        auto it = kSpannerPhaseLatenciesMap.find(key);
        if (it == kSpannerPhaseLatenciesMap.end()) {
            throw std::invalid_argument("Unknown transaction category combination");
        }

        double no_locks_phase_1 = (it->second.no_locks_phase_1 == 0.0) ?
            env.kInRegionTxnReadTimeMs
            : it->second.no_locks_phase_1 * env.kWRTTMs;
        double only_read_locks = it->second.only_read_locks * env.kWRTTMs + env.kComputeTimeMs;
        double read_write_locks = (it->second.read_write_locks == 0.0) ?
            env.kInRegionTxnWriteTimeMs
            : it->second.read_write_locks * env.kWRTTMs;
        double no_locks_phase_2 = it->second.no_locks_phase_2 * env.kWRTTMs;

        double total_latency_wrtts = no_locks_phase_1 + only_read_locks + read_write_locks + no_locks_phase_2;

        success_latency_ms = total_latency_wrtts;
        abort_latency_ms = total_latency_wrtts;

        no_locks_phase_1_ms = no_locks_phase_1;
        only_read_locks_ms = only_read_locks;
        read_write_locks_ms = read_write_locks;
        no_locks_phase_2_ms = no_locks_phase_2;
    }

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

SpannerNetworkingOnlyLatencyAndAbortEstimator::SpannerNetworkingOnlyLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : CachingCategoricalLatencyAndAbortEstimator<SpannerNetworkingOnlyLatencyCategory>(std::move(db_size), workload, environment) {
    PopulateCache();
    abort_rates_.reserve(workload.kTxnTypes.size());
    for (size_t i = 0; i < workload.kTxnTypes.size(); ++i) {
        abort_rates_.push_back(std::make_shared<AbortRate>(0.0));
    }
}

SpannerPhaseLatencies SpannerNetworkingOnlyLatencyAndAbortEstimator::GetPhaseLatencies(const TxnType& txn_type) const {
    SpannerNetworkingOnlyLatencyCategory cat(txn_type, kEnvironment);
    auto it = categories_cache.find(cat);
    if (it != categories_cache.end()) {
        return {
            it->no_locks_phase_1_ms,
            it->only_read_locks_ms,
            it->read_write_locks_ms,
            it->no_locks_phase_2_ms
        };
    }
    throw std::invalid_argument("Unknown transaction category combination");
}


std::vector<std::shared_ptr<AbortRate>> SpannerNetworkingOnlyLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates_;
}

}

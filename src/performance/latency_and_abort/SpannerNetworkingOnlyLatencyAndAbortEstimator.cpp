//
// Created by bori on 6/27/26.
//

#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include <stdexcept>
#include <tuple>

namespace performance {



double SpannerNetworkingOnlyLatencyAndAbortEstimator::GetMinTimeSinceTLatestMs(
    const TxnGeoCategory& geo, const Environment& env) {
    if (geo.kDataReplication == TransactionDataReplication::MRR) {
        // if the data is multi-region replicated, then the coordinator leader took at least 1 WRTT to replicate the commit
        // log after taking the t_latest and before deciding to commit
        return env.kWRTTMs;
    }
    // Writes only: the 0.5 WRTT is the 2PC vote from the other Paxos leaders, and only the shards
    // being written are 2PC participants. A transaction that reads across regions but writes
    // within one has a single participant, so no vote has to travel before it can decide.
    // Tested via .write_value rather than the whole distribution because
    // TxnDataDistribution::operator==(Value) requires BOTH read and write to match, which would
    // mean "fully multi-region" and miss the MR-write/SR-read case.
    if (geo.kDistribution.write_value == TxnDataDistribution::MR) {
        // we assume SRR here. But even then:
        // if the Paxos leaders are in multiple regions, then it took at least 0.5 WRTT for the vote of the other leaders
        // to arrive to the coordinator leader, after the coordinator leader took t_latest and before the coordinator leader deciding to commit
        return 0.5 * env.kWRTTMs;
    }
    return 0.0;
}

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
        // TODO(bori00): a more granular modelling of replication?
        // Spanner can read from the Paxos followers if the read timestamp has advanced enough
        // But in our current modelling we have no way of knowing whether such a replica is available in the transaction's
        // home region or not.
        // As a simplification, we'll assume the following:
        // A. If the data is multi-region replicated, then
        // -> such a replica is available in every region (this is a strong assumption, it doesn't generally hold)
        // -> the time needed for the replica to advance its safe time to what is needed by us is 0.5 WRTT if it's not colocated with the Paxos leader, and 0.0 WRTT else
        // ==> for SR-Home txns, the read can proceed immediately, else, the read requires a 0.5 WRTT wait time for t_safe
        // B. If the data is single-region replicated, then
        // -> the data always needs to be read from the Paxos leader's region
        // => for SR-Home txns, the read can proceed immediately, else, the read requires 1 WRTT to get the data from the Paxos leaders
        if (replication == TransactionDataReplication::MRR) {
            if (locality == TransactionLocality::Home && distribution == TxnDataDistribution::SR) {
                wrtt_count = 0.0;
            } else {
                wrtt_count = 0.5;
            }
        } else {
            if (locality == TransactionLocality::Home && distribution == TxnDataDistribution::SR) {
                wrtt_count = 0.0;
            } else if (locality == TransactionLocality::Remote) {
                wrtt_count = 1.0;
            }
        }
        success_latency_ms = env.kInRegionTxnReadTimeMs + env.kComputeTimeMs + wrtt_count * env.kWRTTMs;
        abort_latency_ms = 0.0;

        no_locks_phase_1_ms = success_latency_ms;
        only_read_locks_ms = 0.0;
        read_write_locks_ms = 0.0;
        no_locks_phase_2_ms = 0.0;
    } else {
        SpannerGeoKey key{replication, distribution.read_value, distribution.write_value, locality};
        auto it = (access_type == TxnAccessType::WO)
            ? kSpannerWOPhaseLatenciesMap.find(key)
            : kSpannerRWPhaseLatenciesMap.find(key);

        if (it == (access_type == TxnAccessType::WO
                     ? kSpannerWOPhaseLatenciesMap.end()
                     : kSpannerRWPhaseLatenciesMap.end())) {
            throw std::invalid_argument("Unknown transaction category combination");
        }

        no_locks_phase_1_ms = it->second.no_locks_phase_1 * env.kWRTTMs;
        if (access_type == TxnAccessType::RW) no_locks_phase_1_ms += env.kInRegionTxnReadTimeMs;
        only_read_locks_ms = env.kComputeTimeMs + it->second.only_read_locks * env.kWRTTMs;
        read_write_locks_ms = env.kInRegionTxnWriteTimeMs + it->second.read_write_locks * env.kWRTTMs;
        no_locks_phase_2_ms = it->second.no_locks_phase_2 * env.kWRTTMs;

        double total_latency_wrtts = no_locks_phase_1_ms + only_read_locks_ms + read_write_locks_ms + no_locks_phase_2_ms;

        success_latency_ms = total_latency_wrtts;
        abort_latency_ms = total_latency_wrtts;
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

std::vector<double> SpannerNetworkingOnlyLatencyAndAbortEstimator::GetPhaseLatenciesForTxn(const TxnType& txn_type) const {
    SpannerPhaseLatencies phases = GetPhaseLatencies(txn_type);
    // The commit wait consumers need min_time_since_t_latest too, so it rides along as the phase
    // after the last networking one rather than as a channel of its own.
    return {phases.no_locks_phase_1, phases.only_read_locks, phases.read_write_locks, phases.no_locks_phase_2,
            GetMinTimeSinceTLatestMs(txn_type.kTxnGeoCategory, kEnvironment)};
}


std::vector<std::shared_ptr<AbortRate>> SpannerNetworkingOnlyLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates_;
}

}

//
// Created by bori on 6/27/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <map>
#include <set>
#include <memory>
#include <cmath>
#include <limits>
#include <tuple>
#include "../workload/config/Environment.h"

namespace performance {

struct SpannerPhaseLatencies {
    double no_locks_phase_1;
    double only_read_locks;
    double read_write_locks;
    double no_locks_phase_2;
};

struct SpannerGeoKey {
    TransactionDataReplication::Value replication;
    TxnDataDistribution::Value read_distribution;
    TxnDataDistribution::Value write_distribution;
    TransactionLocality::Value locality;

    bool operator<(const SpannerGeoKey& other) const {
        if (replication != other.replication) {
            return static_cast<int>(replication) < static_cast<int>(other.replication);
        }
        if (read_distribution != other.read_distribution) {
            return static_cast<int>(read_distribution) < static_cast<int>(other.read_distribution);
        }
        if (write_distribution != other.write_distribution) {
            return static_cast<int>(write_distribution) < static_cast<int>(other.write_distribution);
        }
        return static_cast<int>(locality) < static_cast<int>(other.locality);
    }
};

/**
 * Note: if the read distribution is MR and the write distribution is SR, at the end, the MR read locks need to be released, requiring a WRTT.
 * However, this can happen asynchronously.
 */
inline const std::map<SpannerGeoKey, SpannerPhaseLatencies> kSpannerRWPhaseLatenciesMap = {
    // SRR, Home Locality
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 0.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.5, 0.5, 0.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.5, 1.0, 0.5, 0.0}},

    // SRR, Remote Locality
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 1.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.5, 0.5, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.5, 1.0, 1.0, 0.0}},

    // MRR, Home Locality
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 2.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.5, 0.5, 2.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.5, 1.0, 2.5, 0.0}},

    // MRR, Remote Locality
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 3.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.5, 0.5, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.5, 1.0, 3.0, 0.0}}
};

/**
 * Note: technically the read_distribution parameter doesn't make a difference here.
 */
inline const std::map<SpannerGeoKey, SpannerPhaseLatencies> kSpannerWOPhaseLatenciesMap = {
    // SRR, Home Locality
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 0.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 0.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 0.5, 0.0}},

    // SRR, Remote Locality
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 1.0, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 0.5, 0.0}},
    {{TransactionDataReplication::SRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 1.0, 0.0}},

    // MRR, Home Locality
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 2.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Home},
        {0.0, 0.0, 2.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Home},
        {0.0, 0.5, 2.5, 0.0}},

    // MRR, Remote Locality
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::SR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 3.0, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::SR, TransactionLocality::Remote},
        {0.0, 0.0, 2.5, 0.0}},
    {{TransactionDataReplication::MRR, TxnDataDistribution::MR, TxnDataDistribution::MR, TransactionLocality::Remote},
        {0.0, 0.5, 3.0, 0.0}}
};

/**
 * This model assumes no conflicts between transactions.
 * Consequently stall time is not modelled, and the abort rate is 0.0.
 */
struct SpannerNetworkingOnlyLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;
    TransactionDataReplication replication;


    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    mutable double no_locks_phase_1_ms = 0.0;
    mutable double only_read_locks_ms = 0.0;
    mutable double read_write_locks_ms = 0.0;
    mutable double no_locks_phase_2_ms = 0.0;

    Environment env;

    explicit SpannerNetworkingOnlyLatencyCategory(const TxnType& txn_type, const Environment& env = kDefaultEnvironment);

    bool operator==(const SpannerNetworkingOnlyLatencyCategory& other) const {
        return access_type == other.access_type &&
               distribution == other.distribution &&
               locality == other.locality &&
               replication == other.replication;
    }

    bool operator<(const SpannerNetworkingOnlyLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return static_cast<int>(access_type) < static_cast<int>(other.access_type);
        }
        if (distribution != other.distribution) {
            return distribution < other.distribution;
        }
        if (locality != other.locality) {
            return static_cast<int>(locality) < static_cast<int>(other.locality);
        }
        return static_cast<int>(replication) < static_cast<int>(other.replication);
    }

    bool Matches(const TxnType& txn_type) const;
    void CalculateLatencies() const;
};

class SpannerNetworkingOnlyLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<SpannerNetworkingOnlyLatencyCategory> {
public:
    SpannerNetworkingOnlyLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment);

    /**
     * @brief Time already elapsed since t_latest was taken, by the moment the coordinator leader
     *        decides to commit.
     *
     * Purely a property of the networking a transaction's geo category forces, which is why it
     * lives here rather than in the concurrency-control model that consumes it:
     *   - MRR: at least 1 WRTT, to replicate the commit log cross-region.
     *   - else MR writes: at least 0.5 WRTT, for the other Paxos leaders' 2PC votes to arrive.
     *     Writes decide this, not reads: only written shards are 2PC participants.
     *   - else: nothing has necessarily elapsed.
     *
     * Spanner's commit wait must cover the 2*epsilon uncertainty window, so the part of it still
     * left to wait out at commit time is max(0, 2*epsilon - this).
     */
    static double GetMinTimeSinceTLatestMs(const TxnGeoCategory& geo, const Environment& env);

    SpannerPhaseLatencies GetPhaseLatencies(const TxnType& txn_type) const;
    std::vector<double> GetPhaseLatenciesForTxn(const TxnType& txn_type) const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

private:
    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

}

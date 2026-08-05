//
// Created by bori on 6/26/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <map>
#include <set>
#include <memory>
#include <cmath>
#include <limits>
#include "../workload/config/Environment.h"

namespace performance {

struct DSQLPhaseLatencies {
    double t_adjudicator_decide_wrtt_count{0.0};
    double t_adjudicator_aggregate_wrtt_count{0.0};
    double t_durable_wrtt_count{0.0};
    double t_ack_wrtt_count{0.0};
    double t_reject_wrtt_count{0.0};
};

// Represents the subset of TxnGeoCategory properties that affect latency in this model.
struct DSQLLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;
    TransactionDataReplication replication;

    mutable double commite_time_minus_start_time_ms = 0.0;

    mutable double t_adjudicator_decide_wrtt_count_ = 0.0;
    mutable double t_adjudicator_aggregate_wrtt_count_ = 0.0;
    mutable double t_durable_wrtt_count_ = 0.0;
    mutable double t_ack_wrtt_count_ = 0.0;
    mutable double t_reject_wrtt_count_ = 0.0;

    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    Environment env;

    explicit DSQLLatencyCategory(const TxnType& txn_type, const Environment& env = kDefaultEnvironment);

    bool operator==(const DSQLLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return false;
        }
        if (access_type == TxnAccessType::RO) {
            return true;
        }
        return distribution.write_value == other.distribution.write_value &&
               locality == other.locality &&
               replication == other.replication;
    }

    bool operator<(const DSQLLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return static_cast<int>(access_type) < static_cast<int>(other.access_type);
        }
        if (access_type == TxnAccessType::RO) {
            return false;
        }
        if (distribution.write_value != other.distribution.write_value) {
            return static_cast<int>(distribution.write_value) < static_cast<int>(other.distribution.write_value);
        }
        if (locality != other.locality) {
            return static_cast<int>(locality) < static_cast<int>(other.locality);
        }
        return static_cast<int>(replication) < static_cast<int>(other.replication);
    }

    bool Matches(const TxnType& txn_type) const;
    void CalculateLatencies() const;

    /**
     * @brief Txn A's commit timestamp is assumed to be T_now.latest() + GetCommitTimestampFutureDelta(), where T_now is
     * taken by the adjudicator at the time it decided whether to commit or abort. Before the QP confirms the transaction to
     * the user, it must ensure that this timestamp is verifiably un the past.
     */
    DistributionOfLatency GetCommitWaitPenalty(double t_ack_wrtt_count, double t_durable_wrtt_count) const;

    /**
     * @brief to not block reading operations, commit timestamps are always assigned by the adjudicator *in the future*
     * compared to the real time when the adjudicator decided to commit. This delta DT into the future should be set such that
     * in DT time from now, the data should already be availabel for read (i.e. verifiably durably replicated) in every other
     * region.
     *
     * With multi-region replication, this can be achieved in 0.5 WRTT for systems where replication is considered durable
     * after 2 regions have verifiably replicated the data, and 1.0 otherwise.
     *
     * For now, we apply DT = 0.5 for all transactions.
     */
    double GetCommitTimestampFutureDelta() const;
};

class DSQLLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<DSQLLatencyCategory> {
public:
    DSQLLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment);

    DSQLPhaseLatencies GetPhaseLatencies(const TxnType& txn_type) const;
    std::vector<double> GetPhaseLatenciesForTxn(const TxnType& txn_type) const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

private:
    void VerifyIfReplicationSupported();

    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

}
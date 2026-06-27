//
// Created by bori on 6/26/26.
//

#pragma once

#include "LatencyEstimator.h"
#include "TxnType.h"
#include <map>
#include <set>
#include <memory>
#include <cmath>
#include <limits>
#include "../workload/config/Environment.h"

namespace performance {

// Represents the subset of TxnGeoCategory properties that affect latency in this model.
struct DSQLLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;

    double base_read_time_ms;
    double compute_time_ms;

    double t_adjudicator_decide_wrtt_count;
    double t_adjudicator_aggregate_wrtt_count;
    double t_durable_wrtt_count;
    double t_ack_wrtt_count;
    double t_reject_wrtt_count;

    mutable double success_latency_ms = 0.0;
    mutable double abort_latency_ms = 0.0;

    // This is the time from the transaction start until the adjudicator decided whether it can commit.
    // Concurrent transactions which committed in this time are the ones which, if conflicted with the current transaction,
    // can cause it not to be committed.
    mutable double overlap_time_ms = 0.0;

    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    explicit DSQLLatencyCategory(const TxnType& txn_type);

    bool operator==(const DSQLLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return false;
        }
        if (access_type == TxnAccessType::RO) {
            return true;
        }
        return distribution == other.distribution &&
               locality == other.locality;
    }

    bool operator<(const DSQLLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return static_cast<int>(access_type) < static_cast<int>(other.access_type);
        }
        if (access_type == TxnAccessType::RO) {
            return false;
        }
        if (distribution != other.distribution) {
            return static_cast<int>(distribution) < static_cast<int>(other.distribution);
        }
        return static_cast<int>(locality) < static_cast<int>(other.locality);
    }

    bool Matches(const TxnType& txn_type) const;
    void CalculateLatencies() const;
    double GetAbortProbability(double prob_ww_conflict, double txn_per_second) const;
};

class DSQLLatencyEstimator : public LatencyEstimator {
public:
    DSQLLatencyEstimator(const DBSize& db_size, const Workload& workload);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() override;
    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() override;

private:
    static std::shared_ptr<Latency> ComputeSuccessLatency(const DSQLLatencyCategory& category);
    static std::shared_ptr<Latency> ComputeAbortLatency(const DSQLLatencyCategory& category);

    std::set<DSQLLatencyCategory> categories_cache;
};

}
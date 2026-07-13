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
/**
 * In order for the Crossbar to ensure that it has achieved all updates up to time T, it must wait until
 * it receives a message with timestamp T' > T from all Journal instances. As message passing from the cross-region
 * Journal to the Crossbar in the local region takes 0.5 WRTT, this is a lower bound on the delay that is necessary.
 *
 * If the Crossbar gets throughput-bound, then this delay may get significantly higher.
 *
 * TODO(bori00): can we quentify this better?
 */
constexpr double kDSQLReadDelayWRTT = 0.5;

// Represents the subset of TxnGeoCategory properties that affect latency in this model.
struct DSQLLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;
    TransactionDataReplication replication;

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
};

class DSQLLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<DSQLLatencyCategory> {
public:
    DSQLLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

private:
    void WarnAboutSRRNotSupportedByDSQLByDefault();

    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

}
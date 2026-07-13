//
// Created by bori on 7/13/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <map>
#include <set>
#include <memory>
#include <cmath>
#include <limits>
#include <vector>
#include "../workload/config/Environment.h"

namespace performance {

enum class CockroachLocality : uint8_t {
    Local,
    Remote
};

struct CockroachPhaseLatencies {
    double no_contention_phase_1;
    double read_timestamp_marked;
    double write_intent_stored;
    double no_contention_phase_2;
};

struct CockroachGeoKey {
    CockroachLocality locality_to_coordinator;
    TransactionDataReplication::Value replication;

    bool operator<(const CockroachGeoKey& other) const {
        if (locality_to_coordinator != other.locality_to_coordinator) {
            return static_cast<int>(locality_to_coordinator) < static_cast<int>(other.locality_to_coordinator);
        }
        return static_cast<int>(replication) < static_cast<int>(other.replication);
    }
};

inline const std::map<CockroachGeoKey, CockroachPhaseLatencies> kCockroachPhaseLatenciesMap = {
    // SRR, Local
    {{CockroachLocality::Local, TransactionDataReplication::SRR},
        {0.0, 0.0, 0.0, 0.0}},
    // SRR, Remote
    {{CockroachLocality::Remote, TransactionDataReplication::SRR},
        {0.5, 1.0, 0.5, 0.0}},
    // MRR, Local
    {{CockroachLocality::Local, TransactionDataReplication::MRR},
        {0.0, 0.0, 1.0, 0.0}},
    // MRR, Remote
    {{CockroachLocality::Remote, TransactionDataReplication::MRR},
        {0.5, 0.1, 1.5, 0.0}}
};

struct CockroachNetworkingOnlyLatencyCategory {
    TxnAccessType access_type;
    CockroachLocality locality_to_coordinator;
    TransactionDataReplication replication;

    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    mutable double no_contention_phase_1_ms = 0.0;
    mutable double read_timestamp_marked_ms = 0.0;
    mutable double write_intent_stored_ms = 0.0;
    mutable double no_contention_phase_2_ms = 0.0;

    explicit CockroachNetworkingOnlyLatencyCategory(const TxnType& txn_type);

    bool operator==(const CockroachNetworkingOnlyLatencyCategory& other) const {
        return access_type == other.access_type &&
               locality_to_coordinator == other.locality_to_coordinator &&
               replication == other.replication;
    }

    bool operator<(const CockroachNetworkingOnlyLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return static_cast<int>(access_type) < static_cast<int>(other.access_type);
        }
        if (locality_to_coordinator != other.locality_to_coordinator) {
            return static_cast<int>(locality_to_coordinator) < static_cast<int>(other.locality_to_coordinator);
        }
        return static_cast<int>(replication) < static_cast<int>(other.replication);
    }

    bool Matches(const TxnType& txn_type) const;
    void CalculateLatencies() const;
};

class CockroachNetworkingOnlyLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<CockroachNetworkingOnlyLatencyCategory> {
public:
    CockroachNetworkingOnlyLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    CockroachPhaseLatencies GetPhaseLatencies(const TxnType& txn_type) const;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

private:
    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

} // namespace performance

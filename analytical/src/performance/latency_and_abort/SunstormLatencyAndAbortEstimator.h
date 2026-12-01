//
// Created by bori on 7/12/26.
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

struct SunstormLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;
    TransactionDataReplication replication;

    mutable double overlap_time_ms = 0.0;

    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    Environment env;

    explicit SunstormLatencyCategory(const TxnType& txn_type, const Environment& env = kDefaultEnvironment);

    bool operator==(const SunstormLatencyCategory& other) const {
        return access_type == other.access_type &&
               distribution.write_value == other.distribution.write_value &&
               locality == other.locality &&
               replication == other.replication;
    }

    bool operator<(const SunstormLatencyCategory& other) const {
        if (access_type != other.access_type) {
            return static_cast<int>(access_type) < static_cast<int>(other.access_type);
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

class SunstormLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<SunstormLatencyCategory> {
public:
    SunstormLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment);

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

    std::vector<double> GetProbAbortDueToInvalidReadSnapshot() const;
    std::vector<double> GetProbAbortDueToWWConflict() const;
    std::vector<double> GetProbAbortDueToMRTxnSIRules() const;
    std::vector<double> GetProbAbortDueToPorstgreSQLSIRules() const;

    double CalculateProbInRWConflict(size_t txn_idx) const;
    std::vector<double> CalculateProbInRWConflictForAllTxnTypes() const;
};

} // namespace performance

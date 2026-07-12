//
// Created by bori on 7/10/26.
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

struct SunstormNetworkingOnlyLatencyCategory {
    TxnAccessType access_type;
    TxnDataDistribution distribution;
    TransactionLocality locality;
    TransactionDataReplication replication;

    mutable double overlap_time_ms = 0.0;

    // Precomputed latency objects
    mutable std::shared_ptr<Latency> success_latency_ptr;
    mutable std::shared_ptr<Latency> abort_latency_ptr;

    explicit SunstormNetworkingOnlyLatencyCategory(const TxnType& txn_type);

    bool operator==(const SunstormNetworkingOnlyLatencyCategory& other) const {
        return access_type == other.access_type &&
               distribution.write_value == other.distribution.write_value &&
               locality == other.locality &&
               replication == other.replication;
    }

    bool operator<(const SunstormNetworkingOnlyLatencyCategory& other) const {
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

class SunstormNetworkingOnlyLatencyAndAbortEstimator : public CachingCategoricalLatencyAndAbortEstimator<SunstormNetworkingOnlyLatencyCategory> {
public:
    SunstormNetworkingOnlyLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() override;

private:
    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

}
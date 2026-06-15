//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractAvailabilityEvaluator.h"

namespace reliability {

class IndependentNodesRandomDataPlacementAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    IndependentNodesRandomDataPlacementAvailabilityEvaluator(double failure_rate_years, double MTTR_years) :
        kFailureRateYears(failure_rate_years), kMTTRYears(MTTR_years) {}

    double GetProbNodeFailureWithinMTTR() const;

    double GetProbKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetProbAtMostKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetAvailability(int /* region_count */, int /* AZ_per_region_count */, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) const override;

    static double GetAvailabilityBasedOnFailureCountPerMTTRDistribution(int node_count, const std::vector<double>& failure_count_dist, int shard_count, int max_losable_nodes_per_shard_count, int replicas_per_shard_count);

private:
    double GetAvailabilityWithNoLosableNodes(int node_count) const;

    double GetAvailabilityWithLosableNodes(int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) const;

    const double kFailureRateYears; // The failure rate *per node*, with a unit time of 1 year <=> The expected number of failures per year.
    const double kMTTRYears; // The mean time to recovery after a node failure, assuming active recovery, with a unit time of 1 year.
};

}
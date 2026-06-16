//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractAvailabilityEvaluator.h"

#include "Environment.h"

namespace reliability {

class IndependentNodesRandomDataPlacementAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    IndependentNodesRandomDataPlacementAvailabilityEvaluator(const IndependentNodesEnvironment& environment) :
        kEnvironment(environment) {}

    double GetProbNodeFailureWithinMTTR() const;

    double GetProbKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetProbAtMostKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const override;

    static double GetAvailabilityBasedOnFailureCountPerMTTRDistribution(int node_count, const std::vector<double>& failure_count_dist, int shard_count, int max_losable_nodes_per_shard_count, int replicas_per_shard_count);

private:
    double GetAvailabilityWithNoLosableNodes(int node_count) const;

    double GetAvailabilityWithLosableNodes(int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) const;

    const IndependentNodesEnvironment kEnvironment;
};

}
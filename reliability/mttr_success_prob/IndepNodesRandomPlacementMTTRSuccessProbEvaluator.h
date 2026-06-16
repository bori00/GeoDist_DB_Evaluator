//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractMTTRSuccessProbEvaluator.h"

#include "Environment.h"

namespace reliability {

class IndepNodesRandomPlacementMTTRSuccessProbEvaluator : public AbstractMTTRSuccessProbEvaluator {
public:
    IndepNodesRandomPlacementMTTRSuccessProbEvaluator(const IndepNodesEnvironment& environment) :
        kEnvironment(environment) {}

    double GetProbNodeFailureWithinMTTR() const;

    double GetProbKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetProbAtMostKNodeFailuresWithinMTTR(int nodes_count, int k) const;

    double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy) const override;

    static double GetMTTRSuccessProbBasedOnFailureCountPerMTTRDistribution(int node_count, const std::vector<double>& failure_count_dist, int shard_count, int max_losable_nodes_per_shard_count, int replicas_per_shard_count);

private:
    double GetMTTRSuccessProbWithNoLosableNodes(int node_count) const;

    double GetMTTRSuccessProbWithLosableNodes(int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) const;

    const IndepNodesEnvironment kEnvironment;
};

}
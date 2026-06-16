//
// Created by bori on 6/15/26.
//

#pragma once
#include "AbstractMTTRSuccessProbEvaluator.h"
#include "Environment.h"

namespace  reliability {

// todo(bori00): reconcile naming issue
struct GlobalFailureScenario {
    int failed_regions_count;
    int failed_AZs_count;
    int failed_nodes_count;
};

/*
 * Assumption: each shard is stored in K designated regions.
 *
 * This is just an estimation, not an exact calculation.
 *
 * Details:
 * * Each shard has N replicas overall, which are evenly distributed among the K designated regions.
 * Within the regions, the replicas are evenly distributed among the AZs as well.
 * * The K regions for a shard are randomly selected.
 *
 * Simplification: we do not consider which shard shares a region with which. (*)
 *
 * Algorithm:
 * 1. We calculate the probability for each scenario S described by S=(failed_region_count, failed_AZ_count, failed_node_count),
 * where we only count the AZs failed outside the failed region, and the nodes which failed outside of the failed regions or AZs
 * * 2. We calculate the probability of a given shard failikng in a cenario S. Due to the simplification (s*), shards are considered independent
 * * when the scanario is known, so the probability of no shard failing in scenario S is estimated as P^(shard count).
 * * 3. We integrate over the scenarios.
 *
 * Notes: the number of AZs per region is assumed to be <= 5, the number of regions is also assumed to be a single digit number.
 * Else, the method works, but is computationally expensive.
 */
class DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator : public AbstractMTTRSuccessProbEvaluator {
public:
    DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator(const DepNodesEnvironment& environment) :
        kEnvironment(environment) {
    }

    double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const override;

    double GetShardMTTRSuccessProbGivenScenario(const data_placement::MultiRegionsPlacementStrategy& placement_strategy, GlobalFailureScenario global_scenario, int max_losable_replicas) const;

private:
    const DepNodesEnvironment kEnvironment;
};

}

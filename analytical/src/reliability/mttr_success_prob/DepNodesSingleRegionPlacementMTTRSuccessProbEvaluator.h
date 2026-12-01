//
// Created by bori on 6/15/26.
//

#pragma once
#include "AbstractMTTRSuccessProbEvaluator.h"

#include "DepNodesRandomPlacementMTTRSuccessProbEvaluator.h"
#include "Environment.h"

namespace reliability {

struct Scenario {
    bool home_region_failure;
    int AZ_failure;
    int extra_AZ_failure;
    int transient_failure;
    double scenario_prob;
    double p_given_shard_didnt_fail;
};

/*
 * Assumption: each shard has a designated home region, where most of its replicas are stored.
 *
 * This is just an estimation, not an exact calculation.
 *
 * Details:
 * * Each shard has N replicas overall, out of which N1 are in the home region, and N - N1 in other regions
 * * We apply a simplified model, in which we do not consider where the replicas *not* in the home region are placed, we
 * just assume that they're independent
 * * The N1 replicas in the home region are assumed to be evenly distributed across the AZs of the region
 * (i.e. N1/#AZ replicas in most AZs, N1/#AZ + 1 in some other AZs)
 * * The distribution of the number of shards "homed" in each region is known.
 *
 * Simplification: we assume that within the home region, if the number of shard replicas is not divisible by the number
 * of AZs, then the "extra replica" is contained in the same AZs for all shards.
 *
 * Notes: the number of AZs per region is assumed to be <= 5, the number of regions is also assumed to be a single digit number.
 * Else, the method works, but is computationally expensive.
 */
class DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator : public AbstractMTTRSuccessProbEvaluator {
public:
    DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator(const DepNodesEnvironment& environment) :
        kEnvironment(environment),
        dependent_nodes_random_data_placement_mttr_success_prob_evaluator_(environment),
        transient_independent_nodes_random_data_placement_mttr_success_prob_evaluator_(IndepNodesEnvironment(environment.kTransientFailureRateYears, environment.kMTTRYears)),
        marginal_independent_nodes_random_data_placement_mttr_success_prob_evaluator_(IndepNodesEnvironment(dependent_nodes_random_data_placement_mttr_success_prob_evaluator_.GetProbMarginalNodeFailureWithinMTTR(), environment.kMTTRYears)) {
    }

    double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const override;

    std::vector<Scenario> GetFailureScenarios(const data_placement::RegionPlacementStrategy& home_region_strategy, int max_losable_replicas) const;

private:
    const DepNodesEnvironment kEnvironment;
    DepNodesRandomPlacementMTTRSuccessProbEvaluator dependent_nodes_random_data_placement_mttr_success_prob_evaluator_;
    IndepNodesRandomPlacementMTTRSuccessProbEvaluator marginal_independent_nodes_random_data_placement_mttr_success_prob_evaluator_;
    IndepNodesRandomPlacementMTTRSuccessProbEvaluator transient_independent_nodes_random_data_placement_mttr_success_prob_evaluator_;

};

}

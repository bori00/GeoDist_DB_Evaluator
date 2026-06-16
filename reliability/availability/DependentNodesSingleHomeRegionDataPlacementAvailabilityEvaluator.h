//
// Created by bori on 6/15/26.
//

#pragma once
#include "AbstractAvailabilityEvaluator.h"

#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"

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
class DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator(double transient_failure_rate_years, double MTTR_years, double AZ_failure_rate_years, double MTTR_AZ_years, double region_failure_rate_years, double MTTR_region_years) :
        kTransientFailureRateYears(transient_failure_rate_years), kMTTRYears(MTTR_years),
        kAZFailureRateYears(AZ_failure_rate_years), kMTTRAZYears(MTTR_AZ_years),
        kRegionFailureRateYears(region_failure_rate_years), kMTTRRegionYears(MTTR_region_years),
        dependent_nodes_random_data_placement_availability_evaluator_(transient_failure_rate_years, MTTR_years, AZ_failure_rate_years, MTTR_AZ_years, region_failure_rate_years, MTTR_region_years),
        transient_independent_nodes_random_data_placement_availability_evaluator_(transient_failure_rate_years, MTTR_years),
        marginal_independent_nodes_random_data_placement_availability_evaluator_(dependent_nodes_random_data_placement_availability_evaluator_.GetProbMarginalNodeFailureWithinMTTR(), MTTR_years) {
    }

    double GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const override;

    std::vector<Scenario> GetFailureScenarios(const data_placement::HomeRegionPlacementStrategy& home_region_strategy) const;

private:
    const double kTransientFailureRateYears; // The node-level failure rate (per node), with a unit time of 1 year <=> The expected number of transient node failures per year (per node).
    const double kMTTRYears; // The mean time to recovery after a node failure, assuming active recovery, with a unit time of 1 year.
    const double kAZFailureRateYears;
    const double kMTTRAZYears;
    const double kRegionFailureRateYears;
    const double kMTTRRegionYears;
    DependentNodesRandomDataPlacementAvailabilityEvaluator dependent_nodes_random_data_placement_availability_evaluator_;
    IndependentNodesRandomDataPlacementAvailabilityEvaluator marginal_independent_nodes_random_data_placement_availability_evaluator_;
    IndependentNodesRandomDataPlacementAvailabilityEvaluator transient_independent_nodes_random_data_placement_availability_evaluator_;

};

}



//
// Created by bori on 6/15/26.
//

#pragma once
#include "AbstractAvailabilityEvaluator.h"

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
 * * 2. We calculate the probability of a given shard failikng in a cenario S. Due to the simplification (s*), shar: Pds are considered independent
 * * when the scanario is known, so the probability of no shard failing in scenario S is estimated as P^(shard count).
 * * 3. We integrate over the scenarios.
 *
 * Notes: the number of AZs per region is assumed to be <= 5, the number of regions is also assumed to be a single digit number.
 * Else, the method works, but is computationally expensive.
 */
class DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator : public AbstractAvailabilityEvaluator {
public:
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator(double transient_failure_rate_years, double MTTR_years, double AZ_failure_rate_years, double MTTR_AZ_years, double region_failure_rate_years, double MTTR_region_years) :
        kTransientFailureRateYears(transient_failure_rate_years), kMTTRYears(MTTR_years),
        kAZFailureRateYears(AZ_failure_rate_years), kMTTRAZYears(MTTR_AZ_years),
        kRegionFailureRateYears(region_failure_rate_years), kMTTRRegionYears(MTTR_region_years) {
    }

    double GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const override;

    double GetShardAvailabilityGivenScenario(const data_placement::MultipleHomeRegionsPlacementStrategy& placement_strategy, GlobalFailureScenario global_scenario) const;

private:
    const double kTransientFailureRateYears; // The node-level failure rate (per node), with a unit time of 1 year <=> The expected number of transient node failures per year (per node).
    const double kMTTRYears; // The mean time to recovery after a node failure, assuming active recovery, with a unit time of 1 year.
    const double kAZFailureRateYears;
    const double kMTTRAZYears;
    const double kRegionFailureRateYears;
    const double kMTTRRegionYears;
};

}


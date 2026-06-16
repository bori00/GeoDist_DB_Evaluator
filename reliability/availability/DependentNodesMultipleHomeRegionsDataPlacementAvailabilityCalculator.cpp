//
// Created by bori on 6/15/26.
//

#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include <boost/math/distributions/binomial.hpp>

namespace reliability {

    double DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator::GetShardAvailabilityGivenScenario(
        const data_placement::MultipleHomeRegionsPlacementStrategy& placement_strategy,
        GlobalFailureScenario global_scenario) const {

        // We assume that each AZ has an equal number of nodes.
        assert(placement_strategy.kNodeCount % (placement_strategy.kRegionCount * placement_strategy.kAZPerRegionCount) == 0);
        int nodes_per_AZ_count = placement_strategy.kNodeCount / (placement_strategy.kAZPerRegionCount * placement_strategy.kRegionCount);

        int replicas_per_region_count = placement_strategy.kReplicasPerShardCount / placement_strategy.kHomeRegionsCount;
        int replicas_per_AZ_count = replicas_per_region_count / placement_strategy.kAZPerRegionCount;
        int num_AZs_with_extra_replica = replicas_per_region_count % placement_strategy.kAZPerRegionCount + placement_strategy.kReplicasPerShardCount % placement_strategy.kHomeRegionsCount;

        int AZ_surviving_region_failure_count = (placement_strategy.kRegionCount - global_scenario.failed_regions_count) * placement_strategy.kAZPerRegionCount;

        for (int shard_failed_region_count = 0; shard_failed_region_count <= global_scenario.failed_regions_count; shard_failed_region_count++) {
            double p_shard_region_failues = boost::math::binomial_coefficient<double>(placement_strategy.kHomeRegionsCount, shard_failed_region_count) *
                boost::math::binomial_coefficient<double>(placement_strategy.kRegionCount - placement_strategy.kHomeRegionsCount, global_scenario.failed_regions_count - shard_failed_region_count)
                / boost::math::binomial_coefficient<double>(placement_strategy.kRegionCount, global_scenario.failed_regions_count);

            int shard_AZ_surviving_region_failure_count = (placement_strategy.kHomeRegionsCount - shard_failed_region_count) * placement_strategy.kHomeRegionsCount;

            for (int shard_failed_AZ_count = 0; shard_failed_AZ_count <= global_scenario.failed_AZs_count; shard_failed_AZ_count++) {
                double p_shard_AZ_failues = boost::math::binomial_coefficient<double>(shard_AZ_surviving_region_failure_count, shard_failed_AZ_count) *
                boost::math::binomial_coefficient<double>(AZ_surviving_region_failure_count - shard_failed_AZ_count, global_scenario.failed_AZs_count - shard_failed_AZ_count)
                / boost::math::binomial_coefficient<double>(AZ_surviving_region_failure_count, global_scenario.failed_AZs_count);

                int nodes_surviving_shared_failures_count = nodes_per_AZ_count * (AZ_surviving_region_failure_count - global_scenario.failed_AZs_count);


            }
        }
    }

}
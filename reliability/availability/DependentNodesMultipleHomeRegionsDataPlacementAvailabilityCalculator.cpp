//
// Created by bori on 6/15/26.
//

#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include <boost/math/distributions/binomial.hpp>

namespace reliability {

    double DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator::GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const {
        throw std::runtime_error("GetAvailability not implemented for MultipleHomeRegions yet.");
    }

    double DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator::GetShardAvailabilityGivenScenario(
        const data_placement::MultipleHomeRegionsPlacementStrategy& placement_strategy,
        GlobalFailureScenario global_scenario) const {

        // We assume that each AZ has an equal number of nodes.
        assert(placement_strategy.kNodeCount % (placement_strategy.kRegionCount * placement_strategy.kAZPerRegionCount) == 0);
        int nodes_per_AZ_count = placement_strategy.kNodeCount / (placement_strategy.kAZPerRegionCount * placement_strategy.kRegionCount);

        int replicas_per_AZ_count = placement_strategy.kReplicasPerShardCount / (placement_strategy.kHomeRegionsCount * placement_strategy.kAZPerRegionCount);
        int num_AZs_with_extra_replica = placement_strategy.kReplicasPerShardCount % (placement_strategy.kHomeRegionsCount * placement_strategy.kAZPerRegionCount);

        int AZ_surviving_region_failure_count = (placement_strategy.kRegionCount - global_scenario.failed_regions_count) * placement_strategy.kAZPerRegionCount;
        int nodes_surviving_global_AZ_failures_count = nodes_per_AZ_count * (AZ_surviving_region_failure_count - global_scenario.failed_AZs_count);

        double p_shard_not_fail = 0.0;
        int total_home_AZ_count = placement_strategy.kHomeRegionsCount * placement_strategy.kAZPerRegionCount;

        for (int shard_failed_region_count = std::max(0, global_scenario.failed_regions_count - (placement_strategy.kRegionCount - placement_strategy.kHomeRegionsCount));
             shard_failed_region_count <= std::min(global_scenario.failed_regions_count, placement_strategy.kHomeRegionsCount);
             shard_failed_region_count++) {

            double p_shard_region_failues = boost::math::binomial_coefficient<double>(placement_strategy.kHomeRegionsCount, shard_failed_region_count) *
                boost::math::binomial_coefficient<double>(placement_strategy.kRegionCount - placement_strategy.kHomeRegionsCount, global_scenario.failed_regions_count - shard_failed_region_count)
                / boost::math::binomial_coefficient<double>(placement_strategy.kRegionCount, global_scenario.failed_regions_count);

            int shard_AZ_surviving_region_failure_count = (placement_strategy.kHomeRegionsCount - shard_failed_region_count) * placement_strategy.kAZPerRegionCount;

            for (int shard_failed_AZ_count = std::max(0, global_scenario.failed_AZs_count - (AZ_surviving_region_failure_count - shard_AZ_surviving_region_failure_count));
                 shard_failed_AZ_count <= std::min(global_scenario.failed_AZs_count, shard_AZ_surviving_region_failure_count);
                 shard_failed_AZ_count++) {

                double p_shard_AZ_failues = boost::math::binomial_coefficient<double>(shard_AZ_surviving_region_failure_count, shard_failed_AZ_count) *
                boost::math::binomial_coefficient<double>(AZ_surviving_region_failure_count - shard_AZ_surviving_region_failure_count, global_scenario.failed_AZs_count - shard_failed_AZ_count)
                / boost::math::binomial_coefficient<double>(AZ_surviving_region_failure_count, global_scenario.failed_AZs_count);

                int total_shard_failed_AZ_count = shard_failed_region_count * placement_strategy.kAZPerRegionCount + shard_failed_AZ_count;

                int min_extra_AZ_failure = std::max(0, total_shard_failed_AZ_count - (total_home_AZ_count - num_AZs_with_extra_replica));
                int max_extra_AZ_failure = std::min(total_shard_failed_AZ_count, num_AZs_with_extra_replica);

                for (int extra_AZ_failure_count = min_extra_AZ_failure; extra_AZ_failure_count <= max_extra_AZ_failure; extra_AZ_failure_count++) {
                    double p_extra_AZ_failure_count = boost::math::binomial_coefficient<double>(num_AZs_with_extra_replica, extra_AZ_failure_count) *
                        boost::math::binomial_coefficient<double>(total_home_AZ_count - num_AZs_with_extra_replica, total_shard_failed_AZ_count - extra_AZ_failure_count)
                        / boost::math::binomial_coefficient<double>(total_home_AZ_count, total_shard_failed_AZ_count);

                    int replicas_failed_in_AZ_failures_count = total_shard_failed_AZ_count * replicas_per_AZ_count + extra_AZ_failure_count;
                    int replicas_surviving_AZ_failures_count = placement_strategy.kReplicasPerShardCount - replicas_failed_in_AZ_failures_count;

                    if (replicas_failed_in_AZ_failures_count > placement_strategy.kMaxLosableNodesPerShardCount) {
                        continue;
                    }

                    int remaining_losable = placement_strategy.kMaxLosableNodesPerShardCount - replicas_failed_in_AZ_failures_count;

                    for (int f_replica_shard = 0; f_replica_shard <= std::min(remaining_losable, std::min(global_scenario.failed_nodes_count, replicas_surviving_AZ_failures_count)); f_replica_shard++) {
                        double p_f_replica_shard = boost::math::binomial_coefficient<double>(replicas_surviving_AZ_failures_count, f_replica_shard) *
                            boost::math::binomial_coefficient<double>(nodes_surviving_global_AZ_failures_count - replicas_surviving_AZ_failures_count, global_scenario.failed_nodes_count - f_replica_shard)
                            / boost::math::binomial_coefficient<double>(nodes_surviving_global_AZ_failures_count, global_scenario.failed_nodes_count);

                        p_shard_not_fail += p_shard_region_failues * p_shard_AZ_failues * p_extra_AZ_failure_count * p_f_replica_shard;
                    }
                }
            }
        }
        return p_shard_not_fail;
    }

}
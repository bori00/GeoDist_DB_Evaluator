//
// Created by bori on 6/15/26.
//

#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include <boost/math/distributions/binomial.hpp>

namespace reliability {

    double DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator::GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const {
        auto* strategy = dynamic_cast<const data_placement::MultipleHomeRegionsPlacementStrategy*>(&placement_strategy);
        if (strategy == nullptr) {
            throw std::invalid_argument("This evaluator only supports MultipleHomeRegionsPlacementStrategy");
        }

        DependentNodesRandomDataPlacementAvailabilityEvaluator helper_evaluator(
            kTransientFailureRateYears, kMTTRYears,
            kAZFailureRateYears, kMTTRAZYears,
            kRegionFailureRateYears, kMTTRRegionYears);

        double p_node = helper_evaluator.GetProbTransientNodeFailureWithinMTTR();
        double p_az = helper_evaluator.GetProbAZFailureWithinMTTR();
        double p_region = helper_evaluator.GetProbRegionFailureWithinMTTR();

        double total_availability = 0.0;

        boost::math::binomial dist_R(strategy->kRegionCount, p_region);
        for (int fR = 0; fR <= strategy->kRegionCount; ++fR) {
            double prob_fR = boost::math::pdf(dist_R, fR);
            if (prob_fR < AbstractAvailabilityEvaluator::kProbabilityThreshold) continue;

            int surviving_regions = strategy->kRegionCount - fR;
            int total_surviving_AZs = surviving_regions * strategy->kAZPerRegionCount;

            boost::math::binomial dist_AZ(total_surviving_AZs, p_az);
            for (int fAZ = 0; fAZ <= total_surviving_AZs; ++fAZ) {
                double prob_fAZ = boost::math::pdf(dist_AZ, fAZ);
                if (prob_fAZ < AbstractAvailabilityEvaluator::kProbabilityThreshold) continue;

                int nodes_per_AZ = strategy->kNodeCount / (strategy->kRegionCount * strategy->kAZPerRegionCount);
                int surviving_AZs = total_surviving_AZs - fAZ;
                int total_surviving_nodes = surviving_AZs * nodes_per_AZ;

                boost::math::binomial dist_N(total_surviving_nodes, p_node);
                for (int fN = 0; fN <= total_surviving_nodes; ++fN) {
                    double prob_fN = boost::math::pdf(dist_N, fN);
                    if (prob_fN < AbstractAvailabilityEvaluator::kProbabilityThreshold) continue;

                    GlobalFailureScenario scenario;
                    scenario.failed_regions_count = fR;
                    scenario.failed_AZs_count = fAZ;
                    scenario.failed_nodes_count = fN;

                    double p_shard_av = GetShardAvailabilityGivenScenario(*strategy, scenario);
                    if (p_shard_av > 0) {
                        total_availability += prob_fR * prob_fAZ * prob_fN * std::pow(p_shard_av, strategy->kShardCount);
                    }

                    if (p_node == 0.0) break;
                }
                if (p_az == 0.0) break;
            }
            if (p_region == 0.0) break;
        }

        return total_availability;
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
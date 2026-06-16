//
// Created by bori on 6/15/26.
//


#include "DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.h"
#include <boost/math/distributions/binomial.hpp>


namespace reliability {

   std::vector<Scenario> DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator::GetFailureScenarios(const data_placement::RegionPlacementStrategy& home_region_strategy, int max_losable_replicas) const {
       // We assume that each AZ has an equal number of nodes.
       assert(home_region_strategy.kNodeCount % (home_region_strategy.kRegionCount * home_region_strategy.kAZPerRegionCount) == 0);
       int nodes_per_AZ_count = home_region_strategy.kNodeCount / (home_region_strategy.kAZPerRegionCount * home_region_strategy.kRegionCount);


       // Step 1: get the failure count distribution of nodes outside the home region.
       // We assume that these nodes are independent, i.e. they're all in different regions.
       // Note: AZ-and region-level failures are considered in the marginal node failure rates.
       int outside_nodes_count = home_region_strategy.kReplicasPerShardCount - home_region_strategy.kReplicasInRegionCount;
       std::vector<double> prob_of_at_most_f_replica_failures_in_outside_nodes_dist(outside_nodes_count+1);
       for (int f = 0; f <= outside_nodes_count; f++) {
           prob_of_at_most_f_replica_failures_in_outside_nodes_dist[f] =
               marginal_independent_nodes_random_data_placement_mttr_success_prob_evaluator_.GetProbAtMostKNodeFailuresWithinMTTR(outside_nodes_count, f);
       }

       int replicas_per_AZ_count_base = home_region_strategy.kReplicasInRegionCount / home_region_strategy.kAZPerRegionCount;
       int num_AZs_with_extra_replica = home_region_strategy.kReplicasInRegionCount % home_region_strategy.kAZPerRegionCount;

       boost::math::binomial AZ_failure_count_binomial(home_region_strategy.kAZPerRegionCount, dependent_nodes_random_data_placement_mttr_success_prob_evaluator_.GetProbAZFailureWithinMTTR());

       // Step 2: Consider all failure scenarios, given by the combination of:
       // * the number of failed AZs
       // * the number of failed AZs with an extra replica
       // * and the number of transient failures in the other AZs.
       std::vector<Scenario> failure_scenarios;

       double p_home_region_failure = dependent_nodes_random_data_placement_mttr_success_prob_evaluator_.GetProbRegionFailureWithinMTTR();

       // Step 2.1: consider all cases in terms of the number of AZ failures within the home region.
       for (int AZ_failure_count = 0; AZ_failure_count <= home_region_strategy.kAZPerRegionCount; AZ_failure_count++) {

          double p_AZ_failure_count = boost::math::pdf(AZ_failure_count_binomial, AZ_failure_count);
          double configs_count = AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(home_region_strategy.kAZPerRegionCount, AZ_failure_count);

          // Step 2.2 consider all cases in terms of whether AZs with a base number or an extra number of replicas dies.
          int min_extra_AZ_failure = std::max(0, AZ_failure_count - (home_region_strategy.kAZPerRegionCount - num_AZs_with_extra_replica));
          int max_extra_AZ_failure = std::min(AZ_failure_count, num_AZs_with_extra_replica);
          for (int extra_AZ_failure_count = min_extra_AZ_failure; extra_AZ_failure_count <= max_extra_AZ_failure; extra_AZ_failure_count++) {
              double p_extra_AZ_failure_count = AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(
                  home_region_strategy.kAZPerRegionCount - num_AZs_with_extra_replica,
                  AZ_failure_count - extra_AZ_failure_count) * AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(num_AZs_with_extra_replica, extra_AZ_failure_count)
                  / configs_count;

              int nodes_surviving_AZ_failures_count = (home_region_strategy.kAZPerRegionCount - AZ_failure_count) * nodes_per_AZ_count;
              int replicas_failed_in_AZ_failures_count = AZ_failure_count * replicas_per_AZ_count_base +
                  + extra_AZ_failure_count;
              int replicas_surviving_AZ_failures_count = (home_region_strategy.kAZPerRegionCount - AZ_failure_count) * replicas_per_AZ_count_base +
                  (num_AZs_with_extra_replica - extra_AZ_failure_count);

              // Step 2.3 consider all cases in terms of the number of transiently failed nodes in the surviving AZs.
              for (int f_node = 0; f_node <= nodes_surviving_AZ_failures_count; f_node++) {
                  // At this point we have a complete description of a "scneario".
                  double p_f_node = transient_independent_nodes_random_data_placement_mttr_success_prob_evaluator_.GetProbKNodeFailuresWithinMTTR(nodes_surviving_AZ_failures_count, f_node);
                  double p_scenario = p_AZ_failure_count * p_extra_AZ_failure_count * p_f_node * (1 - p_home_region_failure);


                  // Step 2.3.1: compute the probability that a given shard didn't fail in this scenario.
                  double p_given_shard_didnt_fail = 0.0;
                  double num_configs_f_node = AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(nodes_surviving_AZ_failures_count, f_node);
                  for (int f_replica = std::max(0, f_node - (nodes_surviving_AZ_failures_count - replicas_surviving_AZ_failures_count));
                           f_replica <= std::min(f_node, replicas_surviving_AZ_failures_count); f_replica++) {
                      double p_f_replica = AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(replicas_surviving_AZ_failures_count, f_replica) *
                          AbstractMTTRSuccessProbEvaluator::SafeBinomialCoefficient(nodes_surviving_AZ_failures_count - replicas_surviving_AZ_failures_count, f_node - f_replica)
                              / num_configs_f_node;

                      int remaining_losable_replicas = max_losable_replicas - replicas_failed_in_AZ_failures_count - f_replica;
                      if (remaining_losable_replicas >= 0) {
                          p_given_shard_didnt_fail += p_f_replica * prob_of_at_most_f_replica_failures_in_outside_nodes_dist[std::min(remaining_losable_replicas, outside_nodes_count)];
                      }
                  }

                  failure_scenarios.push_back(Scenario{false, AZ_failure_count, extra_AZ_failure_count, f_node, p_scenario, p_given_shard_didnt_fail});
              }
          }
       }


       // Add scenario for when the entire home region fails.
       double p_given_shard_didnt_fail_region_fail = 0.0;
       int remaining_losable_replicas_region_fail = max_losable_replicas - home_region_strategy.kReplicasInRegionCount;
       if (remaining_losable_replicas_region_fail >= 0) {
           p_given_shard_didnt_fail_region_fail = prob_of_at_most_f_replica_failures_in_outside_nodes_dist[std::min(remaining_losable_replicas_region_fail, outside_nodes_count)];
       }

       failure_scenarios.push_back(Scenario{true, 0, 0, 0, p_home_region_failure, p_given_shard_didnt_fail_region_fail});
       return failure_scenarios;
   }


  double DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator::GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const {
      auto* home_region_strategy = dynamic_cast<const data_placement::RegionPlacementStrategy*>(&placement_strategy);
      if (home_region_strategy == nullptr) {
          throw std::invalid_argument("This evaluator only supports single-home/shard data placement strategies.");
      }


      // Step 2: Consider all failure scenarios, given by the combinatio of:
      // * the number of failed AZs
      // * the number of failed AZs with an extra replica
      // * and the number of transient failures in the other AZs.
      std::vector<Scenario> failure_scenarios = GetFailureScenarios(*home_region_strategy, max_losable_replicas);


      double p_no_shard_failure = 1.0;
      for (int r = 0; r < home_region_strategy->kRegionCount; r++) {
          double p_no_shard_failure_in_region = 0.0;


          for (Scenario scenario : failure_scenarios) {
              p_no_shard_failure_in_region += scenario.scenario_prob *
                  pow(scenario.p_given_shard_didnt_fail, home_region_strategy->kShardsPerRegionDist[r]);
          }


          p_no_shard_failure *= p_no_shard_failure_in_region;
      }


       return p_no_shard_failure;
  }
}




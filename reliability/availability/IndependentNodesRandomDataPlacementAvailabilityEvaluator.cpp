//
// Created by bori on 6/11/26.
//

#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"

#include <boost/math/distributions/poisson.hpp>
#include <boost/math/distributions/binomial.hpp>
#include "cmath"

namespace reliability {
    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbNodeFailureWithinMTTR() const {
        if (kEnvironment.kTransientFailureRateYears == 0.0 || kEnvironment.kMTTRYears == 0.0) {
            return 0.0;
        }
        double failure_rate_per_MTTR = kEnvironment.kTransientFailureRateYears * kEnvironment.kMTTRYears; // The expected number of failrues per MTTR.
        boost::math::poisson poisson_per_node_MTTR(failure_rate_per_MTTR);
        double p_node_fail_within_MTTR = 1 - boost::math::pdf(poisson_per_node_MTTR, 0);
        return p_node_fail_within_MTTR;
    }

    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbKNodeFailuresWithinMTTR(int nodes_count, int k) const {
        double p_fail = GetProbNodeFailureWithinMTTR();
        boost::math::binomial node_failure_count_binomial(nodes_count, p_fail);
        return boost::math::pdf(node_failure_count_binomial, k);
    }

    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbAtMostKNodeFailuresWithinMTTR(int nodes_count, int k) const {
        double p_fail = GetProbNodeFailureWithinMTTR();
        boost::math::binomial node_failure_count_binomial(nodes_count, p_fail);
        return boost::math::cdf(node_failure_count_binomial, k);
    }

    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailabilityWithNoLosableNodes(const int node_count) const {
        return pow(1 - GetProbNodeFailureWithinMTTR(), node_count);
    }

    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailabilityWithLosableNodes(int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count,  bool replicas_share_devices) const {

        if (!replicas_share_devices) {
            double av_shard = GetProbAtMostKNodeFailuresWithinMTTR(replicas_per_shard_count, max_losable_nodes_per_shard_count);
            double av_system = pow(av_shard, shard_count);
            return av_system;
        } else {

            std::vector<double> failure_count_dist(node_count + 1);
            for (int f = 0; f <= node_count; f++) {
                failure_count_dist[f] = GetProbKNodeFailuresWithinMTTR(node_count, f);
            }

            return GetAvailabilityBasedOnFailureCountPerMTTRDistribution(node_count, failure_count_dist, shard_count, max_losable_nodes_per_shard_count, replicas_per_shard_count);
        }
    }

     double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailabilityBasedOnFailureCountPerMTTRDistribution(int node_count, const std::vector<double>& failure_count_dist, int shard_count, int max_losable_nodes_per_shard_count, int replicas_per_shard_count) {
        double av_system = 0;

        for (int f = 0; f <= node_count; f++) {
            // f = number of failed nodes


            double p_given_shard_didnt_fail = 0;
            // A given shard didn't fail if at least i = replicas_per_shard_count - max_losable_nodes_per_shard_count replicas of it survived.
            // We can select the surviving i replicas in boost::math::binomial_coefficient<double>(replicas_per_shard_count, i) ways.
            // We can select the other surviving nodes (which do not hold this shard) in boost::math::binomial_coefficient<double>(node_count - replicas_per_shard_count, node_count - f - i).
            // The total number of ways the f failing nodes can be selected is boost::math::binomial_coefficient<>(node_count, f).
            for (int i = replicas_per_shard_count - max_losable_nodes_per_shard_count; i <= replicas_per_shard_count; i++) {
                // i = surviving nodes from the given shard
                int surviving_nodes = node_count - f;
                int other_nodes = node_count - replicas_per_shard_count;
                int other_surviving_needed = surviving_nodes - i;

                if (other_surviving_needed >= 0 && other_surviving_needed <= other_nodes) {
                    p_given_shard_didnt_fail += boost::math::binomial_coefficient<double>(replicas_per_shard_count, i) *
                        boost::math::binomial_coefficient<double>(other_nodes, other_surviving_needed);
                }
            }
            p_given_shard_didnt_fail /= boost::math::binomial_coefficient<double>(node_count, f);

            double p_no_shard_failed = pow(p_given_shard_didnt_fail, shard_count);

            av_system += failure_count_dist[f] * p_no_shard_failed;
        }

        return av_system;
    }

    double IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const {
        auto* random_strategy = dynamic_cast<const data_placement::RandomPlacementStrategy*>(&placement_strategy);
        if (!random_strategy) {
            throw std::invalid_argument("This evaluator only supports RandomPlacementStrategy");
        }

        if (random_strategy->kMaxLosableNodesPerShardCount == 0) {
            return GetAvailabilityWithNoLosableNodes(random_strategy->kNodeCount);
        }
        else {
            return GetAvailabilityWithLosableNodes(random_strategy->kNodeCount,
                random_strategy->kShardCount,
                random_strategy->kMaxLosableNodesPerShardCount, random_strategy->kReplicasPerShardCount, random_strategy->kShardsShareDevices);
        }
    }
}
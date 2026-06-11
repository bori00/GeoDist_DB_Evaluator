//
// Created by bori on 6/11/26.
//

#include "DependentNodesAvailabilityEvaluator.h"

#include <boost/math/distributions/poisson.hpp>
#include <boost/math/distributions/binomial.hpp>
#include "cmath"

namespace reliability {
    double DependentNodesAvailabilityEvaluator::GetAvailability(int region_count, int AZ_per_region_count,
        int node_count, int shard_count, int max_losable_nodes_per_shard_count,
        int replicas_per_shard_count,  bool replicas_share_devices) const {

        // We assume that each AZ has an equal number of nodes.
        assert(node_count % (region_count * AZ_per_region_count) == 0);

        int nodes_per_AZ_count = node_count / (AZ_per_region_count * region_count);

        // 1. Get the node failure count distribution per AZ, within an MTTR, assuming nodes are independent.
        std::vector<double> prob_of_f_failures_dist(nodes_per_AZ_count+1);
        for (int f = 0; f <= nodes_per_AZ_count; f++) {
            prob_of_f_failures_dist[f] = independent_nodes_availability_evaluator_.GetProbKNodeFailuresWithinMTTR(nodes_per_AZ_count, f);
        }

        // 2. Apply the AZ-level failures.
        double p_AZ_failure_within_MTTR = 0.1; // TODO(bori00): not implemented
        for (int f = 0; f <= nodes_per_AZ_count; f++) {
            prob_of_f_failures_dist[f] *= p_AZ_failure_within_MTTR;
        }
        prob_of_f_failures_dist[0] += p_AZ_failure_within_MTTR;


        // 3. Get the node failure count distribution per region, within an MTTR.
        std::vector<double> prob_of_f_failures_region_dist = ConvoluteProbabilityDistributions(prob_of_f_failures_dist, AZ_per_region_count);

        // 4. Apply region-level failures.
        double p_region_failure_within_MTTR = 0.05; // TODO(bori00): not implemented
        for (int f = 0; f <= nodes_per_AZ_count; f++) {
            prob_of_f_failures_region_dist[f] *= p_region_failure_within_MTTR;
        }
        prob_of_f_failures_region_dist[0] += p_region_failure_within_MTTR;

        // 5. Get the node failure count distribution globally, within an MTTR.
        std::vector<double> prob_of_f_failures_global_dist = ConvoluteProbabilityDistributions(prob_of_f_failures_region_dist, region_count);

        assert(prob_of_f_failures_global_dist.size() == node_count);

        if (max_losable_nodes_per_shard_count == 0) {
            return prob_of_f_failures_global_dist[0];
        } else {
            // TODO(bori00): what if can lose nodes, and replicas do not share devices??? Is still still ok?

            return IndependentNodesAvailabilityEvaluator::GetAvailabilityBasedOnFailureCountPerMTTRDistribution(node_count, prob_of_f_failures_global_dist, shard_count, max_losable_nodes_per_shard_count, replicas_per_shard_count);
        }
    }

    std::vector<double> DependentNodesAvailabilityEvaluator::ConvoluteProbabilityDistributions(const std::vector<double>& distribution, int count) {
        size_t n = distribution.size() - 1;

        std::vector<double> p_current;
        p_current.reserve(n * count + 1);
        std::vector<double> p_next;
        p_next.reserve(n* count + 1);

        p_current.resize(1);
        p_current[0] = 1.0;

        for (int i = 0; i <= count; i++) {
            size_t p_next_size = p_current.size() + n;
            p_next.assign(p_next_size, 0.0);

            for (int f1 = 0; f1 < p_current.size(); f1++) {
                for (int f2 = 0; f2 <= n; f2++) {
                    p_next[f1 + f2] += p_current[f1] * distribution[f2];
                }
            }

            std::swap(p_current, p_next);
        }

        assert(p_current.size() == n * count + 1);
        return p_current;
    }
}
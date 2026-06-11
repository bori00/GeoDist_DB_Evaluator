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
        double p_AZ_failure_within_MTTR = 0.1; // TODO
        for (int f = 0; f <= nodes_per_AZ_count; f++) {
            prob_of_f_failures_dist[f] *= p_AZ_failure_within_MTTR;
        }
        prob_of_f_failures_dist[0] += p_AZ_failure_within_MTTR;



    }
}
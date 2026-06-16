//
// Created by bori on 6/11/26.
//

#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"

#include <boost/math/distributions/poisson.hpp>
#include <boost/math/distributions/binomial.hpp>
#include "cmath"

namespace reliability {

    double DependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbTransientNodeFailureWithinMTTR() const {
        return independent_nodes_availability_evaluator_.GetProbNodeFailureWithinMTTR();
    }

    double DependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbMarginalNodeFailureWithinMTTR() const {
        double p_fail_transient = GetProbTransientNodeFailureWithinMTTR();
        double p_az_fail = GetProbAZFailureWithinMTTR();
        double p_region_fail = GetProbRegionFailureWithinMTTR();
        double p_fail = p_fail_transient + (1 - p_fail_transient) * p_az_fail + (1 - p_fail_transient) * (1 - p_az_fail) * p_region_fail;
        return p_fail;
    }

    double DependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbAZFailureWithinMTTR() const {
        /*
         * Note: an AZ recovery probably lasts much longer than a node recovery → the AZ is failed within an MTTR window
         * (where MTTR refers to a node recovery) if it failed at most MTTR_AZ - MTTR time ago compared to the start of
         * the MTTR window, i.e. MTTR_AZ time ago compared to the end of the MTTR window
         */
        if (kEnvironment.kAZFailureRateYears == 0.0 || kEnvironment.kMTTRAZYears == 0.0) {
            return 0.0;
        }
        double failure_rate_per_MTTR = kEnvironment.kAZFailureRateYears * kEnvironment.kMTTRAZYears; // The expected number of failures per AZ MTTR.
        boost::math::poisson poisson_per_AZ_MTTR(failure_rate_per_MTTR);
        double p_AZ_fail_within_MTTR = 1 - boost::math::pdf(poisson_per_AZ_MTTR, 0);
        return p_AZ_fail_within_MTTR;
    }

    // TODO(bori00): unify these functions, for node, AZ and region
    double DependentNodesRandomDataPlacementAvailabilityEvaluator::GetProbRegionFailureWithinMTTR() const {
        if (kEnvironment.kRegionFailureRateYears == 0.0 || kEnvironment.kMTTRRegionYears == 0.0) {
            return 0.0;
        }
        double failure_rate_per_MTTR = kEnvironment.kRegionFailureRateYears * kEnvironment.kMTTRRegionYears; // The expected number of failures per AZ MTTR.
        boost::math::poisson poisson_per_region_MTTR(failure_rate_per_MTTR);
        double p_region_fail_within_MTTR = 1 - boost::math::pdf(poisson_per_region_MTTR, 0);
        return p_region_fail_within_MTTR;
    }

    double DependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const {
        auto* random_strategy = dynamic_cast<const data_placement::RandomPlacementStrategy*>(&placement_strategy);
        if (!random_strategy) {
            throw std::invalid_argument("This evaluator only supports RandomPlacementStrategy");
        }

        // We assume that each AZ has an equal number of nodes.
        assert(random_strategy->kNodeCount % (random_strategy->kRegionCount * random_strategy->kAZPerRegionCount) == 0);

        int nodes_per_AZ_count = random_strategy->kNodeCount / (random_strategy->kAZPerRegionCount * random_strategy->kRegionCount);

        // 1. Get the node failure count distribution per AZ, within an MTTR, assuming nodes are independent.
        std::vector<double> prob_of_f_failures_dist(nodes_per_AZ_count+1);
        for (int f = 0; f <= nodes_per_AZ_count; f++) {
            prob_of_f_failures_dist[f] = independent_nodes_availability_evaluator_.GetProbKNodeFailuresWithinMTTR(nodes_per_AZ_count, f);
        }

        // 2. Apply the AZ-level failures.
        ApplyGlobalFailureRisk(prob_of_f_failures_dist, GetProbAZFailureWithinMTTR());


        // 3. Get the node failure count distribution per region, within an MTTR.
        std::vector<double> prob_of_f_failures_region_dist = ConvoluteProbabilityDistributions(prob_of_f_failures_dist, random_strategy->kAZPerRegionCount);

        // 4. Apply region-level failures.
        ApplyGlobalFailureRisk(prob_of_f_failures_region_dist, GetProbRegionFailureWithinMTTR());

        // 5. Get the node failure count distribution globally, within an MTTR.
        std::vector<double> prob_of_f_failures_global_dist = ConvoluteProbabilityDistributions(prob_of_f_failures_region_dist, random_strategy->kRegionCount);

        assert(prob_of_f_failures_global_dist.size() == random_strategy->kNodeCount + 1);

        if (random_strategy->kMaxLosableNodesPerShardCount == 0) {
            return prob_of_f_failures_global_dist[0];
        } else {
            // TODO(bori00): what if can lose nodes, and replicas do not share devices??? Is still still ok?

            return IndependentNodesRandomDataPlacementAvailabilityEvaluator::GetAvailabilityBasedOnFailureCountPerMTTRDistribution(random_strategy->kNodeCount, prob_of_f_failures_global_dist, random_strategy->kShardCount, random_strategy->kMaxLosableNodesPerShardCount, random_strategy->kReplicasPerShardCount);
        }
    }

    void DependentNodesRandomDataPlacementAvailabilityEvaluator::ApplyGlobalFailureRisk(std::vector<double>& failure_count_distribution, double prob_global_failure) {
        for (int f = 0; f <= failure_count_distribution.size() - 1; f++) {
            failure_count_distribution[f] *= (1 - prob_global_failure);
        }
        failure_count_distribution.back() += prob_global_failure;
    }

    std::vector<double> DependentNodesRandomDataPlacementAvailabilityEvaluator::ConvoluteProbabilityDistributions(const std::vector<double>& distribution, int count) {
        size_t n = distribution.size() - 1;

        std::vector<double> p_current;
        p_current.reserve(n * count + 1);
        std::vector<double> p_next;
        p_next.reserve(n* count + 1);

        p_current.resize(1);
        p_current[0] = 1.0;

        for (int i = 0; i < count; i++) {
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
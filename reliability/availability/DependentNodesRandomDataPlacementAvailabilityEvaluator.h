//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractAvailabilityEvaluator.h"
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"

namespace reliability {

class DependentNodesRandomDataPlacementAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    DependentNodesRandomDataPlacementAvailabilityEvaluator(double transient_failure_rate_years, double MTTR_years, double AZ_failure_rate_years, double MTTR_AZ_years, double region_failure_rate_years, double MTTR_region_years) :
        kTransientFailureRateYears(transient_failure_rate_years), kMTTRYears(MTTR_years),
        kAZFailureRateYears(AZ_failure_rate_years), kMTTRAZYears(MTTR_AZ_years),
        kRegionFailureRateYears(region_failure_rate_years), kMTTRRegionYears(MTTR_region_years),
        independent_nodes_availability_evaluator_(transient_failure_rate_years, MTTR_years){
    }

    double GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const override;

    double GetProbTransientNodeFailureWithinMTTR() const;

    double GetProbMarginalNodeFailureWithinMTTR() const;

    double GetProbAZFailureWithinMTTR() const;

    double GetProbRegionFailureWithinMTTR() const;

    // TODO(bori00): this should be separated from this class.
    static std::vector<double> ConvoluteProbabilityDistributions(const std::vector<double>& distribution, int count);

    static void ApplyGlobalFailureRisk(std::vector<double>& failure_count_distribution, double prob_global_failure);

private:
    const double kTransientFailureRateYears; // The node-level failure rate (per node), with a unit time of 1 year <=> The expected number of transient node failures per year (per node).
    const double kMTTRYears; // The mean time to recovery after a node failure, assuming active recovery, with a unit time of 1 year.
    const double kAZFailureRateYears;
    const double kMTTRAZYears;
    const double kRegionFailureRateYears;
    const double kMTTRRegionYears;

    IndependentNodesRandomDataPlacementAvailabilityEvaluator independent_nodes_availability_evaluator_;
};

}

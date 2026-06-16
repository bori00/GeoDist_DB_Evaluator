//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractAvailabilityEvaluator.h"
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"

#include "Environment.h"

namespace reliability {

class DependentNodesRandomDataPlacementAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    DependentNodesRandomDataPlacementAvailabilityEvaluator(const DependentNodesEnvironment& environment) :
        kEnvironment(environment),
        independent_nodes_availability_evaluator_(IndependentNodesEnvironment(environment.kTransientFailureRateYears, environment.kMTTRYears)){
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
    const DependentNodesEnvironment kEnvironment;

    IndependentNodesRandomDataPlacementAvailabilityEvaluator independent_nodes_availability_evaluator_;
};

}

//
// Created by bori on 6/11/26.
//

#pragma once

#include <vector>

#include "AbstractMTTRSuccessProbEvaluator.h"
#include "IndepNodesRandomPlacementMTTRSuccessProbEvaluator.h"

#include "Environment.h"

namespace reliability {

class DepNodesRandomPlacementMTTRSuccessProbEvaluator : public AbstractMTTRSuccessProbEvaluator {
public:
    DepNodesRandomPlacementMTTRSuccessProbEvaluator(const DepNodesEnvironment& environment) :
        kEnvironment(environment),
        independent_nodes_mttr_success_prob_evaluator_(IndepNodesEnvironment(environment.kTransientFailureRateYears, environment.kMTTRYears)){
    }

    double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const override;

    double GetProbTransientNodeFailureWithinMTTR() const;

    double GetProbMarginalNodeFailureWithinMTTR() const;

    double GetProbAZFailureWithinMTTR() const;

    double GetProbRegionFailureWithinMTTR() const;

    // TODO(bori00): this should be separated from this class.
    static std::vector<double> ConvoluteProbabilityDistributions(const std::vector<double>& distribution, int count);

    static void ApplyGlobalFailureRisk(std::vector<double>& failure_count_distribution, double prob_global_failure);

private:
    const DepNodesEnvironment kEnvironment;

    IndepNodesRandomPlacementMTTRSuccessProbEvaluator independent_nodes_mttr_success_prob_evaluator_;
};

}

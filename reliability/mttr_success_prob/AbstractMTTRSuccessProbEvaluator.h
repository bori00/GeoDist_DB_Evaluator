//
// Created by bori on 6/10/26.
//

#pragma once
#include "../data_placement/PlacementStrategy.h"

namespace reliability {

class AbstractMTTRSuccessProbEvaluator {
public:
    virtual double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const = 0;

    static constexpr double kProbabilityThreshold = 1e-18;

protected:
    AbstractMTTRSuccessProbEvaluator() {};
};

}

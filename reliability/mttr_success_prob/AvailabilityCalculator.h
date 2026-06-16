//
// Created by bori on 6/16/26.
//

#pragma once

#include <memory>
#include "Environment.h"
#include "DataUsage.h"
#include "AbstractMTTRSuccessProbEvaluator.h"
#include "../data_placement/PlacementStrategy.h"

namespace reliability {

class AvailabilityCalculator {
public:
    AvailabilityCalculator(const AbstractEnvironment& environment, data_placement::PlacementType placement_type);

    double Calculate(const data_placement::PlacementStrategy& placement_strategy, const DataUsage& usage) const;

private:
    const AbstractEnvironment& kEnvironment;
    std::unique_ptr<AbstractMTTRSuccessProbEvaluator> evaluator_;
};

}

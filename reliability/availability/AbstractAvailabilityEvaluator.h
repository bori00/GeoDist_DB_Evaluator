//
// Created by bori on 6/10/26.
//

#pragma once
#include "../data_placement/DataPlacementStrategy.h"

namespace reliability {

class AbstractAvailabilityEvaluator {
public:
    virtual double GetAvailability(const data_placement::DataPlacementStrategy& placement_strategy) const = 0;

protected:
    AbstractAvailabilityEvaluator() {};
};

}

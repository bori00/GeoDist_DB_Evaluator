//
// Created by bori on 6/16/26.
//

#pragma once

#include <memory>
#include <string>
#include "AbstractAvailabilityEvaluator.h"
#include "Environment.h"

namespace reliability {

enum class EnvironmentType {
    IndependentNodes,
    DependentNodes
};

enum class PlacementType {
    Random,
    SingleHomeRegion,
    MultipleHomeRegions
};

class AvailabilityEvaluatorFactory {
public:
    /**
     * @brief Creates an availability evaluator based on environment type and placement type.
     * @param env_type Type of the environment (Independent or Dependent nodes).
     * @param placement_type Type of data placement (Random, Single Home Region, or Multiple Home Regions).
     * @param environment The environment parameters.
     * @return A unique pointer to the created AbstractAvailabilityEvaluator.
     * @throws std::invalid_argument if the pairing of environment and placement type is not supported.
     */
    static std::unique_ptr<AbstractAvailabilityEvaluator> Create(
        EnvironmentType env_type,
        PlacementType placement_type,
        const AbstractEnvironment& environment);
};

}

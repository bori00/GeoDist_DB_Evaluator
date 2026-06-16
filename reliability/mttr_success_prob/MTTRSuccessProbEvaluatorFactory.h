//
// Created by bori on 6/16/26.
//

#pragma once

#include <memory>
#include <string>
#include "AbstractMTTRSuccessProbEvaluator.h"
#include "Environment.h"

namespace reliability {

enum class EnvironmentType {
    IndepNodes,
    DepNodes
};

enum class PlacementType {
    Random,
    SingleRegion,
    MultiRegions
};

class MTTRSuccessProbEvaluatorFactory {
public:
    /**
     * @brief Creates an mttr_success_prob evaluator based on environment type and placement type.
     * @param env_type Type of the environment (Indep or Dependent nodes).
     * @param placement_type Type of data placement (Random, Single Home Region, or Multi Home Regions).
     * @param environment The environment parameters.
     * @return A unique pointer to the created AbstractMTTRSuccessProbEvaluator.
     * @throws std::invalid_argument if the pairing of environment and placement type is not supported.
     */
    static std::unique_ptr<AbstractMTTRSuccessProbEvaluator> Create(
        EnvironmentType env_type,
        PlacementType placement_type,
        const AbstractEnvironment& environment);
};

}

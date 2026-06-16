//
// Created by bori on 6/16/26.
//

#include "MTTRSuccessProbEvaluatorFactory.h"
#include "IndepNodesRandomPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesRandomPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.h"
#include <stdexcept>

namespace reliability {

std::unique_ptr<AbstractMTTRSuccessProbEvaluator> MTTRSuccessProbEvaluatorFactory::Create(
    EnvironmentType env_type,
    PlacementType placement_type,
    const AbstractEnvironment& environment) {

    if (env_type == EnvironmentType::IndepNodes) {
        if (placement_type == PlacementType::Random) {
            const auto& env = static_cast<const IndepNodesEnvironment&>(environment);
            return std::make_unique<IndepNodesRandomPlacementMTTRSuccessProbEvaluator>(env);
        }
    } else if (env_type == EnvironmentType::DepNodes) {
        const auto& env = static_cast<const DepNodesEnvironment&>(environment);
        if (placement_type == PlacementType::Random) {
            return std::make_unique<DepNodesRandomPlacementMTTRSuccessProbEvaluator>(env);
        } else if (placement_type == PlacementType::SingleRegion) {
            return std::make_unique<DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator>(env);
        } else if (placement_type == PlacementType::MultiRegions) {
            return std::make_unique<DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator>(env);
        }
    }

    throw std::invalid_argument("Unsupported pairing of EnvironmentType and PlacementType.");
}

}

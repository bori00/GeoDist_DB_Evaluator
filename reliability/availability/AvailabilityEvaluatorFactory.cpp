//
// Created by bori on 6/16/26.
//

#include "AvailabilityEvaluatorFactory.h"
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include <stdexcept>

namespace reliability {

std::unique_ptr<AbstractAvailabilityEvaluator> AvailabilityEvaluatorFactory::Create(
    EnvironmentType env_type,
    PlacementType placement_type,
    const AbstractEnvironment& environment) {

    if (env_type == EnvironmentType::IndependentNodes) {
        if (placement_type == PlacementType::Random) {
            const auto& env = static_cast<const IndependentNodesEnvironment&>(environment);
            return std::make_unique<IndependentNodesRandomDataPlacementAvailabilityEvaluator>(env);
        }
    } else if (env_type == EnvironmentType::DependentNodes) {
        const auto& env = static_cast<const DependentNodesEnvironment&>(environment);
        if (placement_type == PlacementType::Random) {
            return std::make_unique<DependentNodesRandomDataPlacementAvailabilityEvaluator>(env);
        } else if (placement_type == PlacementType::SingleHomeRegion) {
            return std::make_unique<DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator>(env);
        } else if (placement_type == PlacementType::MultipleHomeRegions) {
            return std::make_unique<DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator>(env);
        }
    }

    throw std::invalid_argument("Unsupported pairing of EnvironmentType and PlacementType.");
}

}

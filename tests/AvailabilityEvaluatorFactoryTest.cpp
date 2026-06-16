//
// Created by bori on 6/16/26.
//

#include <gtest/gtest.h>
#include "AvailabilityEvaluatorFactory.h"
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator.h"
#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"

namespace reliability {

class AvailabilityEvaluatorFactoryTest : public ::testing::Test {
protected:
    IndependentNodesEnvironment independent_env{0.1, 0.001};
    DependentNodesEnvironment dependent_env{0.1, 0.001, 0.01, 0.002, 0.001, 0.005};
};

TEST_F(AvailabilityEvaluatorFactoryTest, CreateIndependentNodesRandom) {
    auto evaluator = AvailabilityEvaluatorFactory::Create(
        EnvironmentType::IndependentNodes,
        PlacementType::Random,
        independent_env);
    EXPECT_NE(dynamic_cast<IndependentNodesRandomDataPlacementAvailabilityEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(AvailabilityEvaluatorFactoryTest, CreateDependentNodesRandom) {
    auto evaluator = AvailabilityEvaluatorFactory::Create(
        EnvironmentType::DependentNodes,
        PlacementType::Random,
        dependent_env);
    EXPECT_NE(dynamic_cast<DependentNodesRandomDataPlacementAvailabilityEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(AvailabilityEvaluatorFactoryTest, CreateDependentNodesSingleHomeRegion) {
    auto evaluator = AvailabilityEvaluatorFactory::Create(
        EnvironmentType::DependentNodes,
        PlacementType::SingleHomeRegion,
        dependent_env);
    EXPECT_NE(dynamic_cast<DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(AvailabilityEvaluatorFactoryTest, CreateDependentNodesMultipleHomeRegions) {
    auto evaluator = AvailabilityEvaluatorFactory::Create(
        EnvironmentType::DependentNodes,
        PlacementType::MultipleHomeRegions,
        dependent_env);
    EXPECT_NE(dynamic_cast<DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator*>(evaluator.get()), nullptr);
}

TEST_F(AvailabilityEvaluatorFactoryTest, UnsupportedPairingThrows) {
    EXPECT_THROW(
        AvailabilityEvaluatorFactory::Create(
            EnvironmentType::IndependentNodes,
            PlacementType::SingleHomeRegion,
            independent_env),
        std::invalid_argument);

    EXPECT_THROW(
        AvailabilityEvaluatorFactory::Create(
            EnvironmentType::IndependentNodes,
            PlacementType::MultipleHomeRegions,
            independent_env),
        std::invalid_argument);
}

}

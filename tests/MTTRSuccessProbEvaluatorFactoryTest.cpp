//
// Created by bori on 6/16/26.
//

#include <gtest/gtest.h>
#include "MTTRSuccessProbEvaluatorFactory.h"
#include "IndepNodesRandomPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesRandomPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.h"
#include "DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.h"

namespace reliability {

class MTTRSuccessProbEvaluatorFactoryTest : public ::testing::Test {
protected:
    IndepNodesEnvironment independent_env{0.1, 0.001};
    DepNodesEnvironment dependent_env{0.1, 0.001, 0.01, 0.002, 0.001, 0.005};
};

TEST_F(MTTRSuccessProbEvaluatorFactoryTest, CreateIndepNodesRandom) {
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(
        EnvironmentType::IndepNodes,
        PlacementType::Random,
        independent_env);
    EXPECT_NE(dynamic_cast<IndepNodesRandomPlacementMTTRSuccessProbEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(MTTRSuccessProbEvaluatorFactoryTest, CreateDepNodesRandom) {
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(
        EnvironmentType::DepNodes,
        PlacementType::Random,
        dependent_env);
    EXPECT_NE(dynamic_cast<DepNodesRandomPlacementMTTRSuccessProbEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(MTTRSuccessProbEvaluatorFactoryTest, CreateDepNodesSingleRegion) {
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(
        EnvironmentType::DepNodes,
        PlacementType::SingleRegion,
        dependent_env);
    EXPECT_NE(dynamic_cast<DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(MTTRSuccessProbEvaluatorFactoryTest, CreateDepNodesMultiRegions) {
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(
        EnvironmentType::DepNodes,
        PlacementType::MultiRegions,
        dependent_env);
    EXPECT_NE(dynamic_cast<DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator*>(evaluator.get()), nullptr);
}

TEST_F(MTTRSuccessProbEvaluatorFactoryTest, UnsupportedPairingThrows) {
    EXPECT_THROW(
        MTTRSuccessProbEvaluatorFactory::Create(
            EnvironmentType::IndepNodes,
            PlacementType::SingleRegion,
            independent_env),
        std::invalid_argument);

    EXPECT_THROW(
        MTTRSuccessProbEvaluatorFactory::Create(
            EnvironmentType::IndepNodes,
            PlacementType::MultiRegions,
            independent_env),
        std::invalid_argument);
}

}

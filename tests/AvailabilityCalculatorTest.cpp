//
// Created by bori on 6/16/26.
//

#include <gtest/gtest.h>
#include "AvailabilityCalculator.h"
#include "Environment.h"
#include "MTTRSuccessProbEvaluatorFactory.h"
#include "../reliability/data_placement/PlacementStrategy.h"

namespace reliability {

class AvailabilityCalculatorTest : public ::testing::Test {
protected:
    IndepNodesEnvironment env{0.1, 0.001};
    data_placement::RandomPlacementStrategy strategy{3, 3, 100, 1000, 1, 3, true};
};

TEST_F(AvailabilityCalculatorTest, CalculateSyncUsesZeroMaxLosable) {
    AvailabilityCalculator calc(env, data_placement::PlacementType::Random);
    double avail = calc.Calculate(strategy, DataUsage::Sync());
    
    auto sync_strategy = strategy.CloneWithMaxLosable(0);
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(data_placement::PlacementType::Random, env);
    double expected = evaluator->GetMTTRSuccessProb(*sync_strategy);
    
    EXPECT_DOUBLE_EQ(avail, expected);
}

TEST_F(AvailabilityCalculatorTest, CalculateQuorumUsesCorrectMaxLosable) {
    AvailabilityCalculator calc(env, data_placement::PlacementType::Random);
    // N=3, R=2, W=2 -> K=2 -> max_losable = 3-2 = 1
    double avail = calc.Calculate(strategy, DataUsage::Quorum(2, 2));
    
    auto quorum_strategy = strategy.CloneWithMaxLosable(1);
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(data_placement::PlacementType::Random, env);
    double expected = evaluator->GetMTTRSuccessProb(*quorum_strategy);
    
    EXPECT_DOUBLE_EQ(avail, expected);
}

}

//
// Created by bori on 6/16/26.
//

#include <gtest/gtest.h>
#include <cmath>
#include "DurabilityCalculator.h"
#include "Environment.h"
#include "MTTRSuccessProbEvaluatorFactory.h"
#include "../reliability/data_placement/PlacementStrategy.h"

namespace reliability {

class DurabilityCalculatorTest : public ::testing::Test {
protected:
    IndepNodesEnvironment env{0.1, 0.001};
    data_placement::RandomPlacementStrategy strategy{3, 3, 100, 1000, 1, 3, true};
};

TEST_F(DurabilityCalculatorTest, CalculateSyncUsesNMinusOneMaxLosableAndPower) {
    DurabilityCalculator calc(env, data_placement::PlacementType::Random);
    double durability = calc.Calculate(strategy, DataUsage::Sync());
    
    // N=3, k=2
    auto sync_strategy = strategy.CloneWithMaxLosable(2);
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(data_placement::PlacementType::Random, env);
    double prob_mttr = evaluator->GetMTTRSuccessProb(*sync_strategy);
    double expected = std::pow(prob_mttr, 1.0 / env.GetMTTRYears());
    
    EXPECT_DOUBLE_EQ(durability, expected);
}

TEST_F(DurabilityCalculatorTest, CalculateQuorumUsesNMinusRMaxLosableAndPower) {
    DurabilityCalculator calc(env, data_placement::PlacementType::Random);
    // N=3, R=2, W=2 -> max_losable = 3-2 = 1
    double durability = calc.Calculate(strategy, DataUsage::Quorum(2, 2));
    
    auto quorum_strategy = strategy.CloneWithMaxLosable(1);
    auto evaluator = MTTRSuccessProbEvaluatorFactory::Create(data_placement::PlacementType::Random, env);
    double prob_mttr = evaluator->GetMTTRSuccessProb(*quorum_strategy);
    double expected = std::pow(prob_mttr, 1.0 / env.GetMTTRYears());
    
    EXPECT_DOUBLE_EQ(durability, expected);
}

}

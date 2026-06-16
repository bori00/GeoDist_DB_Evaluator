#include <gtest/gtest.h>
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include <cmath>

namespace reliability {

class IndependentNodesAvailabilityEvaluatorTest : public ::testing::Test {
protected:
    double failure_rate_years = 1.0; // 1 failure per node expected in a year
    double mttr_years = 0.01; // 1 year / 100 = ~ 3days
    IndependentNodesEnvironment env{failure_rate_years, mttr_years};
    IndependentNodesRandomDataPlacementAvailabilityEvaluator evaluator{env};
};

TEST_F(IndependentNodesAvailabilityEvaluatorTest, PerfectAvailability_NoLosableReplicas) {
    IndependentNodesEnvironment perfect_env{0.0, 0.5};
    IndependentNodesRandomDataPlacementAvailabilityEvaluator perfect_evaluator{perfect_env};
    // 1 region, 1 AZ, 1 node, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 1, 1, 0, 1, false));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, PerfectAvailability_ZeroMTTR) {
    IndependentNodesEnvironment perfect_env{1.0, 0.0};
    IndependentNodesRandomDataPlacementAvailabilityEvaluator perfect_evaluator{perfect_env};
    double av = perfect_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 1, 1, 0, 1, false));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, HelperFunctions_Probabilities) {
    // failure_rate = 1.0, mttr = 0.01 => lambda = 0.01
    // p_fail = 1 - exp(-0.01) approx 0.009950166
    double p_fail_expected = 1 - std::exp(-0.01);
    EXPECT_NEAR(evaluator.GetProbNodeFailureWithinMTTR(), p_fail_expected, 1e-9);

    // 2 nodes, k=1 failure
    // P(k=1) = 2 * p_fail * (1-p_fail)
    double p_k1_expected = 2 * p_fail_expected * (1 - p_fail_expected);
    EXPECT_NEAR(evaluator.GetProbKNodeFailuresWithinMTTR(2, 1), p_k1_expected, 1e-9);

    // 2 nodes, at most 1 failure
    // P(k<=1) = P(k=0) + P(k=1)
    double p_at_most_1_expected = std::pow(1 - p_fail_expected, 2) + p_k1_expected;
    EXPECT_NEAR(evaluator.GetProbAtMostKNodeFailuresWithinMTTR(2, 1), p_at_most_1_expected, 1e-9);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, EdgeCase_ZeroNodes) {
    // Although likely not a valid production scenario, checking for stability.
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 0, 0, 0, 0, false));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, SharedDevices_SingleNode) {
    // 1 node, 1 shard, 1 max losable, 1 replica, shared devices
    // Should survive if 0 or 1 node fails. With 1 node, it always survives if max_losable=1.
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 1, 1, 1, 1, true));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, PerfectAvailability_LosableReplicas) {
    IndependentNodesEnvironment perfect_env{0.0, 0.5};
    IndependentNodesRandomDataPlacementAvailabilityEvaluator perfect_evaluator{perfect_env};
    // 1 region, 1 AZ, 1 node, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 3, 2, 1, 3, true));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, NoLosableNodes) {
    // With 0 losable nodes, availability should be av_node ^ node_count
    int node_count = 3;
    double p_fail_node = 1 - std::exp(-failure_rate_years * mttr_years);
    double av_node = 1 - p_fail_node;
    double expected = std::pow(av_node, node_count);
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, node_count, 1, 0, 1, false));
    EXPECT_NEAR(av, expected, 1e-9);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, LosableNodes_OneShard) {
    // 3 nodes, 1 shard, 1 max losable, 3 replicas, independent devices
    // p_node_fail_within_MTTR = 1 - exp(-failure_rate * mttr) is a common approx, 
    // but the code uses Poisson pdf(0) which is exp(-lambda)
    double p_fail = 1 - std::exp(-failure_rate_years * mttr_years);
    
    // The shard survives f=if at most 1 node dies.
    // For 3 replicas, 1 max losable:
    // av_shard = (1-p_fail)^3 + 3 * p_fail * (1-p_fail)^2
    double q = 1 - p_fail;
    double expected_av_shard = std::pow(q, 3) + 3 * p_fail * std::pow(q, 2);
    
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 3, 1, 1, 3, false));
    EXPECT_NEAR(av, expected_av_shard, 1e-4);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, Complex_IndependentReplicas) {
    // 6 nodes, 2 shards, 1 max losable, 3 replicas, independent devices
    // failure_rate = 1.0, mttr = 0.01 => p_fail = 1 - exp(-0.01) approx 0.00995016625
    // av_shard = P(X <= 1) for X ~ Bin(3, p_fail)
    // av_shard = (1-p_fail)^3 + 3 * p_fail * (1-p_fail)^2 = q^2 * (3 - 2q) where q = 1-p_fail = exp(-0.01)
    // av_shard = 0.9997049444458925
    // av_system = av_shard^shard_count = 0.9997049444458925^2 = 0.9994099926993356
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 6, 2, 1, 3, false));
    EXPECT_NEAR(av, 0.9994099926993356, 1e-12);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, Complex_SharedDevices) {
    // 3 nodes, 2 shards, 1 max losable, 2 replicas, shared devices
    // p_fail = 1 - exp(-0.01) approx 0.00995016625
    // dist: f=0: 0.9704455335, f=1: 0.0292594109, f=2: 0.0002940547, f=3: 0.0000009852
    // p_given_shard_didnt_fail(f):
    // f=0: 1.0
    // f=1: 1.0
    // f=2: 2/3
    // f=3: 0.0
    // av_system = dist[0]*1^2 + dist[1]*1^2 + dist[2]*(2/3)^2 + dist[3]*0^2
    // av_system = 0.9704455335 + 0.0292594109 + 0.0002940547 * 4/9 = 0.9998356470688
    double av = evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 3, 2, 1, 2, true));
    EXPECT_NEAR(av, 0.9998356470688, 1e-10);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, SharedDevices_HigherFailureRate) {
    IndependentNodesEnvironment high_env{failure_rate_years * 10, mttr_years};
    IndependentNodesRandomDataPlacementAvailabilityEvaluator evaluator_high{high_env};

    // 3 nodes, 3 shards, 1 max losable, 2 replicas, shared devices.
    // p_node_fail_within_MTTR = 1 - exp(-failure_rate * mttr) is a common approx,
    // but the code uses Poisson pdf(0) which is exp(-lambda)
    double p_fail = 1 - std::exp(-failure_rate_years * 10 * mttr_years);

    // All Shards survive if
    // A) at most 1 node dies.
    // For 3 replicas, 1 max losable:
    // av_shard = (1-p_fail)^3 + 3 * p_fail * (1-p_fail)^2
    double q = 1 - p_fail;
    double case_a_av_shard = std::pow(q, 3) + 3 * p_fail * std::pow(q, 2);

    // OR
    // B) 2 nodes die but all nodes happen to have a replica in the surviving node.
    // p(all nodes have a replica in the surviving node) = (2/3) ^ 3
    double case_b_av_shard = 3 * std::pow(p_fail, 2) * q * std::pow(2/3, 3);

    double expected_av = case_a_av_shard + case_b_av_shard;

    double av = evaluator_high.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 3, 3, 1, 2, true));

    EXPECT_NEAR(av, expected_av, 1e-2);
}

} // namespace reliability

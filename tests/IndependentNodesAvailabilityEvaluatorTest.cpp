#include <gtest/gtest.h>
#include "IndependentNodesAvailabilityEvaluator.h"
#include <cmath>

namespace reliability {

class IndependentNodesAvailabilityEvaluatorTest : public ::testing::Test {
protected:
    double failure_rate_years = 1.0; // 1 failure per node expected in a year
    double mttr_years = 0.01; // 1 year / 100 = ~ 3days
    IndependentNodesAvailabilityEvaluator evaluator{failure_rate_years, mttr_years};
};

TEST_F(IndependentNodesAvailabilityEvaluatorTest, PerfectAvailability_NoLosableReplicas) {
    IndependentNodesAvailabilityEvaluator perfect_evaluator{0.0, 0.5};
    // 1 region, 1 AZ, 1 node, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(1, 1, 1, 1, 0, 1, false);
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, PerfectAvailability_LosableReplicas) {
    IndependentNodesAvailabilityEvaluator perfect_evaluator{0.0, 0.5};
    // 1 region, 1 AZ, 1 node, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(1, 1, 3, 2, 1, 3, true);
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, NoLosableNodes) {
    // With 0 losable nodes, availability should be av_node ^ node_count
    int node_count = 3;
    double p_fail_node = 1 - std::exp(-failure_rate_years * mttr_years);
    double av_node = 1 - p_fail_node;
    double expected = std::pow(av_node, node_count);
    double av = evaluator.GetAvailability(1, 1, node_count, 1, 0, 1, false);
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
    
    double av = evaluator.GetAvailability(1, 1, 3, 1, 1, 3, false);
    EXPECT_NEAR(av, expected_av_shard, 1e-4);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, SharedDevices) {
    // 3 nodes, 3 shards, 1 max losable, 2 replicas, shared devices.
    // p_node_fail_within_MTTR = 1 - exp(-failure_rate * mttr) is a common approx,
    // but the code uses Poisson pdf(0) which is exp(-lambda)
    double p_fail = 1 - std::exp(-failure_rate_years * mttr_years);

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

    double av = evaluator.GetAvailability(1, 1, 3, 3, 1, 2, true);

    EXPECT_NEAR(av, expected_av, 1e-4);
}

TEST_F(IndependentNodesAvailabilityEvaluatorTest, SharedDevices_HigherFailureRate) {
    IndependentNodesAvailabilityEvaluator evaluator{failure_rate_years * 10, mttr_years};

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

    double av = evaluator.GetAvailability(1, 1, 3, 3, 1, 2, true);

    EXPECT_NEAR(av, expected_av, 1e-2);
}

} // namespace reliability

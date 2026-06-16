#include <gtest/gtest.h>
#include "DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator.h"
#include <cmath>
#include <vector>

namespace reliability {

class DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest : public ::testing::Test {
protected:
    double transient_failure_rate = 1.0;
    double mttr = 0.01;
    double az_failure_rate = 0.1;
    double mttr_az = 0.05;
    double region_failure_rate = 0.01;
    double mttr_region = 0.2;

    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator evaluator{DependentNodesEnvironment{
        transient_failure_rate, mttr,
        az_failure_rate, mttr_az,
        region_failure_rate, mttr_region
    }};
};

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, PerfectAvailability) {
    // 0 failure rates
    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator perfect_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 0, 0}};
    
    std::vector<int> shards_dist = {10}; // 10 shards in region 0
    data_placement::HomeRegionPlacementStrategy strategy(
        1,   // region_count
        1,   // AZ_per_region_count
        1,   // node_count
        10,  // shard_count
        0,   // max_losable
        1,   // replicas_per_shard
        1,   // replicas_in_home_region
        shards_dist
    );

    double av = perfect_evaluator.GetAvailability(strategy);
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, TotalRegionFailure) {
    // Very high region failure rate
    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator failing_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 1e10, 0.01}};
    
    std::vector<int> shards_dist = {1}; 
    data_placement::HomeRegionPlacementStrategy strategy(1, 1, 1, 1, 0, 1, 1, shards_dist);

    double av = failing_evaluator.GetAvailability(strategy);
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, MultiRegion_NoFailures) {
    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator perfect_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 0, 0}
};
    
    std::vector<int> shards_dist = {5, 5}; // 2 regions
    data_placement::HomeRegionPlacementStrategy strategy(2, 1, 2, 10, 0, 1, 1, shards_dist);

    double av = perfect_evaluator.GetAvailability(strategy);
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, Complex_Scenario) {
    // 2 regions, 3 AZs/region, 2 nodes/AZ => 6 nodes/region => 12 nodes total
    // 3 replicas total, 2 in home region, 1 outside.
    // 10 shards total, 5 homed in each region.
    // max_losable = 1.
    
    std::vector<int> shards_dist = {5, 5};
    data_placement::HomeRegionPlacementStrategy strategy(
        2,  // region_count
        3,  // AZ_per_region_count
        12, // node_count (6 per region)
        10, // shard_count
        1,  // max_losable
        3,  // replicas_per_shard
        2,  // replicas_in_home_region
        shards_dist
    );

    // failure_rate = 1.0, mttr = 0.01 => p_node = 1 - exp(-0.01) = 0.009950166
    // az_fail = 0.1, mttr_az = 0.01 => p_az = 1 - exp(-0.001) = 0.000999500
    // reg_fail = 0.01, mttr_reg = 0.01 => p_reg = 1 - exp(-0.0001) = 0.000099995

    DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator complex_eval{DependentNodesEnvironment{
        1.0, 0.01,  // transient
        0.1, 0.01,  // AZ
        0.01, 0.01  // Region
    }};

    double av = complex_eval.GetAvailability(strategy);
    // We expect high availability, slightly less than 1.0
    EXPECT_GT(av, 0.998);
    EXPECT_LT(av, 1.0);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, ScenarioProbabilities_SumToOne) {
    // 1 region, 3 AZs, 6 nodes total (2 per AZ)
    // 3 replicas total, 2 in home region, 1 outside.
    std::vector<int> shards_dist = {10};
    data_placement::HomeRegionPlacementStrategy strategy(
        1,  // region_count
        3,  // AZ_per_region_count
        6,  // node_count
        10, // shard_count
        1,  // max_losable
        3,  // replicas_per_shard
        2,  // replicas_in_home_region
        shards_dist
    );

    auto scenarios = evaluator.GetFailureScenarios(strategy);
    
    double total_prob = 0.0;
    for (const auto& s : scenarios) {
        total_prob += s.scenario_prob;
    }

    // The sum of probabilities of all mutually exclusive scenarios should be 1.0
    EXPECT_NEAR(total_prob, 1.0, 1e-9);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, ScenarioProbabilities_SpecificScenarios) {
    // 1 region, 3 AZs, 3 nodes (1 per AZ)
    // 2 replicas in home region (so 1 AZ has 0, 2 AZs have 1)
    std::vector<int> shards_dist = {1};
    data_placement::HomeRegionPlacementStrategy strategy(1, 3, 3, 1, 1, 2, 2, shards_dist);

    auto scenarios = evaluator.GetFailureScenarios(strategy);

    // Verify region failure scenario probability
    bool found_region_fail = false;
    // p_reg_expected is calculated in the evaluator using Poisson distribution logic:
    // lambda = rate * mttr
    // p = 1 - exp(-lambda)
    double p_reg_expected = 1 - std::exp(-region_failure_rate * mttr_region);
    
    for (const auto& s : scenarios) {
        if (s.home_region_failure) {
            EXPECT_NEAR(s.scenario_prob, p_reg_expected, 1e-9);
            found_region_fail = true;
        }
    }
    EXPECT_TRUE(found_region_fail);
}

TEST_F(DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest, ScenarioProbabilities_SpecificNonEdgeCase) {
    // 1 region, 3 AZs, 3 nodes (1 per AZ)
    // 2 replicas in home region
    std::vector<int> shards_dist = {1};
    data_placement::HomeRegionPlacementStrategy strategy(1, 3, 3, 1, 1, 2, 2, shards_dist);

    auto scenarios = evaluator.GetFailureScenarios(strategy);

    // Target scenario: 
    // - home_region_failure = false
    // - AZ_failure_count = 1
    // - extra_AZ_failure_count = 1
    // - f_node = 0

    // Probabilities from evaluator parameters:
    double p_reg = 1 - std::exp(-region_failure_rate * mttr_region);
    double p_az = 1 - std::exp(-az_failure_rate * mttr_az);
    double p_node = 1 - std::exp(-transient_failure_rate * mttr);

    // Expected components:
    // 1. P(AZ_fail = 1) = C(3, 1) * p_az^1 * (1-p_az)^2
    double p_az_fail_1 = 3 * p_az * std::pow(1 - p_az, 2);
    // 2. P(extra_AZ_fail = 1 | AZ_fail = 1) = C(2, 1) * C(1, 0) / C(3, 1) = 2/3
    double p_extra_given_az = 2.0 / 3.0;
    // 3. P(f_node = 0 | 2 nodes surviving) = (1-p_node)^2
    double p_node_0 = std::pow(1 - p_node, 2);
    // 4. P(no region failure) = 1 - p_reg
    double p_no_reg = 1 - p_reg;

    double p_expected = p_az_fail_1 * p_extra_given_az * p_node_0 * p_no_reg;

    bool found = false;
    for (const auto& s : scenarios) {
        if (!s.home_region_failure && s.AZ_failure == 1 && s.extra_AZ_failure == 1 && s.transient_failure == 0) {
            EXPECT_NEAR(s.scenario_prob, p_expected, 1e-9);
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found);
}

} // namespace reliability

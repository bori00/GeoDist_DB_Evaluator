#include <gtest/gtest.h>
#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include <cmath>

namespace reliability {

TEST(DependentNodesMultipleHomeRegionsTest, GetShardAvailabilityGivenScenario_Basic) {
    DependentNodesEnvironment env(0, 0, 0, 0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    
    // 3 regions, 3 AZs/region, 100 nodes per AZ (900 total)
    // 3 home regions, 10 replicas total.
    // max losable = 1.
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 3, 900, 100, 1, 10, 3);
    
    GlobalFailureScenario scenario;
    scenario.failed_regions_count = 1;
    scenario.failed_AZs_count = 0;
    scenario.failed_nodes_count = 0;

    // As an entire region, with at least 3 replicas, have died, the shard has for sure died.
    double av = evaluator.GetShardAvailabilityGivenScenario(strategy, scenario);
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetShardAvailabilityGivenScenario_HighLosable) {
    DependentNodesEnvironment env(0, 0, 0, 0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    // R=10, max_losable=4, need 6.
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 3, 900, 100, 4, 10, 3);
    
    GlobalFailureScenario scenario;
    scenario.failed_regions_count = 1;
    scenario.failed_AZs_count = 0;
    scenario.failed_nodes_count = 0;

    // As an entire region died, but there are no other failures, the shard has lost 3 or 4 replicas, so it is for sure still available.
    double av = evaluator.GetShardAvailabilityGivenScenario(strategy, scenario);
    EXPECT_NEAR(av, 1.0, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetShardAvailabilityGivenScenario_ExtraAZ) {
    DependentNodesEnvironment env(0, 0, 0, 0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    // R=2, max_losable=0, need 2. H=1, A=2.
    // One AZ has 1, another has 1.
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(1, 2, 200, 100, 0, 2, 1);
    
    GlobalFailureScenario scenario;
    scenario.failed_regions_count = 0;
    scenario.failed_AZs_count = 1;
    scenario.failed_nodes_count = 0;
    
    double av = evaluator.GetShardAvailabilityGivenScenario(strategy, scenario);
    // One AZ failed, so one replica failed. Shard fails.
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetShardAvailabilityGivenScenario_ExtraAZ_2) {
    DependentNodesEnvironment env(0, 0, 0, 0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    // R=3, max_losable=1, need 2. H=1, A=2.
    // AZ1 has 2, AZ2 has 1.
    // If AZ1 fails: 2 failed. (2 > 1, fail)
    // If AZ2 fails: 1 failed. (1 <= 1, survive)
    // Each AZ has 0.5 prob of being the failed one.
    // av = 0.5 * 0 + 0.5 * 1 = 0.5.
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(1, 2, 200, 100, 1, 3, 1);
    
    GlobalFailureScenario scenario;
    scenario.failed_regions_count = 0;
    scenario.failed_AZs_count = 1;
    scenario.failed_nodes_count = 0;
    
    double av = evaluator.GetShardAvailabilityGivenScenario(strategy, scenario);
    EXPECT_NEAR(av, 0.5, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_Simple) {
    // 2 regions, 1 AZ/region, 2 nodes total.
    // 1 home region, 1 replica total, max losable = 0, shard count = 1.
    // Set lambda such that p_region = 0.1 exactly.
    double lambda_mttr = -std::log(0.9);
    DependentNodesEnvironment env(0, 0, 0, 0, lambda_mttr, 1.0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(2, 1, 2, 1, 0, 1, 1);
    
    // Scenarios:
    // fR=0 (p=0.81): Home region survives. Shard survives.
    // fR=1 (p=0.18): Home region failed (1/2) or other failed (1/2). P(survive|fR=1) = 0.5.
    // fR=2 (p=0.01): Home region failed. Shard fails.
    // total = 0.81 * 1.0 + 0.18 * 0.5 + 0.01 * 0 = 0.90.
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.9, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_PerfectAvailability) {
    DependentNodesEnvironment env(0, 0, 0, 0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 3, 900, 100, 1, 10, 3);
    EXPECT_DOUBLE_EQ(evaluator.GetAvailability(strategy), 1.0);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_TotalFailure) {
    // Set lambda such that p_region approx 1.0.
    DependentNodesEnvironment env(0, 0, 0, 0, 100, 1.0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 3, 900, 100, 1, 10, 3);
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.0, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_MultiReplicaMixedAZ) {
    // 1 region, 2 AZs, 4 nodes total (2 per AZ).
    // 1 home region, 3 replicas total, max losable = 1.
    // AZ1 has 2 replicas, AZ2 has 1 replica.
    // p_az = 0.5 (lambda = -log(0.5)).
    double lambda_az = -std::log(0.5);
    DependentNodesEnvironment env(0, 0, lambda_az, 1.0, 0, 0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(1, 2, 4, 1, 1, 3, 1);

    // Scenarios:
    // fAZ=0 (p=0.25): Both survive. Shard survives.
    // fAZ=1 (p=0.50): 
    //   If AZ1 fails (1/2): 2 replicas failed > 1. Fail.
    //   If AZ2 fails (1/2): 1 replica failed <= 1. Survive.
    //   P(survive|fAZ=1) = 0.5.
    // fAZ=2 (p=0.25): Both failed. Fail.
    // total = 0.25 * 1.0 + 0.50 * 0.5 + 0.25 * 0 = 0.50.
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.5, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_ComplexMultiRegion) {
    // 3 regions, 1 AZ/region, 3 nodes total.
    // 2 home regions per shard, 2 replicas total (1 per home region).
    // 2 shards total, max losable = 0.
    // p_region = 0.1.
    double lambda_r = -std::log(0.9);
    DependentNodesEnvironment env(0, 0, 0, 0, lambda_r, 1.0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 1, 3, 2, 0, 2, 2);

    // Scenarios for fR (total regions = 3, p = 0.1):
    // fR=0: p = 0.9^3 = 0.729. Shards survive. P(system survives | fR=0) = 1.0.
    // fR=1: p = 3 * 0.9^2 * 0.1 = 0.243.
    //   A shard has 2/3 chance of having the failed region as one of its 2 home regions.
    //   If it does (2/3): shard fails.
    //   If it doesn't (1/3): shard survives.
    //   P(shard survives | fR=1) = 1/3.
    //   P(system survives | fR=1) = (1/3)^2 = 1/9.
    // fR=2: p = 3 * 0.9 * 0.1^2 = 0.027.
    //   A shard survives only if both its home regions are the one surviving region. 
    //   Impossible since replicas are distributed among home regions (1 each).
    //   P(shard survives | fR=2) = 0.
    // fR=3: p = 0.1^3 = 0.001. All fail.

    // Total = 0.729 * 1.0 + 0.243 * (1/9) + 0 + 0 = 0.729 + 0.027 = 0.756.
    
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.756, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_ComplexWithFaultTolerance) {
    // 3 regions, 1 AZ/region, 3 nodes total.
    // 2 home regions per shard, 3 replicas total.
    // Placement: Home1 has 2 replicas, Home2 has 1 replica.
    // 1 shard total, max losable = 1.
    // p_region = 0.1.
    double lambda_r = -std::log(0.9);
    DependentNodesEnvironment env(0, 0, 0, 0, lambda_r, 1.0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 1, 3, 1, 1, 3, 2);

    // Scenarios for fR (total regions = 3, p = 0.1):
    // fR=0: p = 0.729. Shard survives.
    // fR=1: p = 0.243.
    //   Home regions are H1, H2. Other is O.
    //   Possible home sets (C(3,2)=3): {H1,H2}, {H1,O}, {H2,O}.
    //   If the failed region is:
    //   - H1 (1/3 prob): 2 replicas fail. 2 > 1. Shard fails.
    //   - H2 (1/3 prob): 1 replica fails. 1 <= 1. Shard survives.
    //   - O  (1/3 prob): 0 replicas fail. 0 <= 1. Shard survives.
    //   P(shard survives | fR=1) = 1/3 + 1/3 = 2/3.
    // fR=2: p = 0.027.
    //   - If H1 and H2 both fail: 3 failed. Fail.
    //   - If H1 and O fail: 2 failed. Fail.
    //   - If H2 and O fail: 1 failed. Survive!
    //   Wait, let's re-calculate P(survive | fR=2):
    //   Combinations of 2 failed regions (C(3,2)=3): {H1,H2}, {H1,O}, {H2,O}.
    //   Only {H2,O} failing allows survival (1 replica failed).
    //   P(shard survives | fR=2) = 1/3.
    // fR=3: p = 0.001. All fail.

    // Total = 0.729 * 1.0 + 0.243 * (2/3) + 0.027 * (1/3) = 0.729 + 0.162 + 0.009 = 0.900.
    
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.9, 1e-9);
}

TEST(DependentNodesMultipleHomeRegionsTest, GetAvailability_ComplexWithFaultToleranceTwoShards) {
    // Same as GetAvailability_ComplexWithFaultTolerance but with 2 shards.
    // 3 regions, 1 AZ/region, 3 nodes total.
    // 2 home regions per shard, 3 replicas total.
    // 2 shards total, max losable = 1.
    // p_region = 0.1.
    double lambda_r = -std::log(0.9);
    DependentNodesEnvironment env(0, 0, 0, 0, lambda_r, 1.0);
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(env);
    data_placement::MultipleHomeRegionsPlacementStrategy strategy(3, 1, 3, 2, 1, 3, 2);

    // Scenarios for fR (total regions = 3, p = 0.1):
    // fR=0: p = 0.729. Both survive (1.0^2).
    // fR=1: p = 0.243. P(shard survive) = 2/3. P(both survive) = (2/3)^2 = 4/9.
    // fR=2: p = 0.027. P(shard survive) = 1/3. P(both survive) = (1/3)^2 = 1/9.
    // fR=3: p = 0.001. Fail.

    // Total = 0.729 * 1.0 + 0.243 * (4/9) + 0.027 * (1/9) = 0.729 + 0.108 + 0.003 = 0.840.
    
    EXPECT_NEAR(evaluator.GetAvailability(strategy), 0.84, 1e-9);
}

}

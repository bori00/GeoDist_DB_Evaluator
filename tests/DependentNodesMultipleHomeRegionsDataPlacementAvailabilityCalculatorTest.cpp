#include <gtest/gtest.h>
#include "DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h"
#include <cmath>

namespace reliability {

TEST(DependentNodesMultipleHomeRegionsTest, GetShardAvailabilityGivenScenario_Basic) {
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(0, 0, 0, 0, 0, 0);
    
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
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(0, 0, 0, 0, 0, 0);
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
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(0, 0, 0, 0, 0, 0);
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
    DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator evaluator(0, 0, 0, 0, 0, 0);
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

}

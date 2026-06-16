#include <gtest/gtest.h>
#include "DependentNodesRandomDataPlacementAvailabilityEvaluator.h"
#include <cmath>
#include <numeric>

namespace reliability {

class DependentNodesAvailabilityEvaluatorTest : public ::testing::Test {
protected:
    double transient_failure_rate = 1.0;
    double mttr = 0.01;
    double az_failure_rate = 0.1;
    double mttr_az = 0.05;
    double region_failure_rate = 0.01;
    double mttr_region = 0.2;

    DependentNodesEnvironment environment_{transient_failure_rate, mttr,
        az_failure_rate, mttr_az,
        region_failure_rate, mttr_region};

    DependentNodesRandomDataPlacementAvailabilityEvaluator evaluator{
        environment_
    };
};

TEST_F(DependentNodesAvailabilityEvaluatorTest, HelperFunctions_Probabilities) {
    // AZ failure prob: 1 - exp(-0.1 * 0.05) = 1 - exp(-0.005)
    double p_az_expected = 1 - std::exp(-az_failure_rate * mttr_az);
    EXPECT_NEAR(evaluator.GetProbAZFailureWithinMTTR(), p_az_expected, 1e-9);

    // Region failure prob: 1 - exp(-0.01 * 0.2) = 1 - exp(-0.002)
    double p_region_expected = 1 - std::exp(-region_failure_rate * mttr_region);
    EXPECT_NEAR(evaluator.GetProbRegionFailureWithinMTTR(), p_region_expected, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, ConvoluteProbabilityDistributions_Basic) {
    // Single node distribution: 90% survive, 10% fail
    std::vector<double> dist = {0.9, 0.1};
    int count = 2;

    auto dist_convoluted = DependentNodesRandomDataPlacementAvailabilityEvaluator::ConvoluteProbabilityDistributions(dist, count);

    // Expected for 2 nodes:
    // 0 fails: 0.9 * 0.9 = 0.81
    // 1 fail: 2 * 0.9 * 0.1 = 0.18
    // 2 fails: 0.1 * 0.1 = 0.01
    // Note: The current implementation has a bug in the loop (runs count+1 times), 
    // and the assertion will fail if run.

    EXPECT_NEAR(dist_convoluted[0], 0.81, 1e-9);
    EXPECT_NEAR(dist_convoluted[1], 0.18, 1e-9);
    EXPECT_NEAR(dist_convoluted[2], 0.01, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, ApplyGlobalFailureRisk_SumOne) {
    std::vector<double> dist = {0.9, 0.1};
    double prob_global = 0.05;
    
    // We write the test expecting a valid distribution (sum = 1.0)
    DependentNodesRandomDataPlacementAvailabilityEvaluator::ApplyGlobalFailureRisk(dist, prob_global);
    double sum = std::accumulate(dist.begin(), dist.end(), 0.0);
    EXPECT_NEAR(sum, 1.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, ApplyGlobalFailureRisk_TotalFailure) {
    std::vector<double> dist = {0.9, 0.05, 0.03, 0.02};
    double prob_global = 1.0;

    DependentNodesRandomDataPlacementAvailabilityEvaluator::ApplyGlobalFailureRisk(dist, prob_global);
    EXPECT_NEAR(dist[3], 1.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_PerfectScenario) {
    DependentNodesRandomDataPlacementAvailabilityEvaluator perfect_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 0, 0}};
    // 1 region, 1 AZ, 4 nodes, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 4, 1, 0, 1, false));
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalRegionFailure) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesRandomDataPlacementAvailabilityEvaluator failing_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 1e10, 0.01}};
    double av = failing_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 4, 1, 0, 1, false));
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalRegionFailure_2) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesRandomDataPlacementAvailabilityEvaluator failing_evaluator{DependentNodesEnvironment{0, 0, 0, 0, 2, 100}};
    double av = failing_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 4, 1, 0, 1, false));
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalAZFailure) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesRandomDataPlacementAvailabilityEvaluator failing_evaluator{DependentNodesEnvironment{0, 0, 1e10, 0.1, 0, 0}};
    double av = failing_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 4, 1, 0, 1, false));
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

    TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalAZFailure_2) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesRandomDataPlacementAvailabilityEvaluator failing_evaluator{DependentNodesEnvironment{0, 0, 2, 100, 0, 0}};
    double av = failing_evaluator.GetAvailability(data_placement::RandomPlacementStrategy(1, 1, 4, 1, 0, 1, false));
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, Complex_MultiRegion_MultiAZ) {
    // 2 regions, 2 AZs/region, 1 node/AZ => 4 nodes total
    // 1 shard, 1 max losable, 2 replicas
    // transient = 1.0, mttr = 0.01 => p_n = 1 - exp(-0.01) = 0.009950166
    // az_fail = 0.1, mttr_az = 0.01 => p_az = 1 - exp(-0.001) = 0.000999500
    // reg_fail = 0.01, mttr_reg = 0.01 => p_reg = 1 - exp(-0.0001) = 0.000099995

    DependentNodesRandomDataPlacementAvailabilityEvaluator complex_eval{DependentNodesEnvironment{
        1.0, 0.01,  // transient
        0.1, 0.01,  // AZ
        0.01, 0.01  // Region
    }};

    // 1. Per AZ (1 node):
    // dist_az_orig = {0.990049834, 0.009950166}
    // Apply AZ fail:
    // dist_az[0] = 0.990049834 * (1 - 0.000999500) = 0.98906026
    // dist_az[1] = 0.009950166 * (1 - 0.000999500) + 0.000999500 = 0.01093974

    // 2. Per Region (2 AZs):
    // dist_reg_orig = Conv(dist_az, 2):
    // f=0: 0.98906026^2 = 0.97824020
    // f=1: 2 * 0.98906026 * 0.01093974 = 0.02164023
    // f=2: 0.01093974^2 = 0.00011968
    // Apply Region fail (p_reg = 0.000099995):
    // dist_reg[0] = 0.97824020 * (1 - 0.000099995) = 0.97814238
    // dist_reg[1] = 0.02164023 * (1 - 0.000099995) = 0.02163807
    // dist_reg[2] = 0.00011968 * (1 - 0.000099995) + 0.000099995 = 0.00021966

    // 3. Global (2 Regions):
    // dist_glob = Conv(dist_reg, 2):
    // f=0: 0.97814238^2 = 0.95676251
    // f=1: 2 * 0.97814238 * 0.02163807 = 0.04233008
    // f=2: 0.02163807^2 + 2 * 0.97814238 * 0.00021966 = 0.00046821 + 0.00042973 = 0.00089794
    // f=3: 2 * 0.02163807 * 0.00021966 = 0.00000951
    // f=4: 0.00021966^2 = 0.00000005

    // 4. p_given_shard_didnt_fail(f) for n=4, r=2, max_losable=1:
    // f=0: 1.0
    // f=1: 1.0 (at least 1 replica always survives)
    // f=2: (C(2,1)*C(2,1) + C(2,2)*C(2,0)) / C(4,2) = (4+1)/6 = 5/6 = 0.83333333
    // f=2  shard fails only if the two replicas are exactly on the two failing nodes, which has a 1/6 chance
    // f=3: (C(2,1)*C(2,0) + 0) / C(4,3) = 2/4 = 0.5
    // f=3: shard doesn't fail if one out of the two replicas is on the non-failing node, which has a 0.5 chance
    // f=4: 0.0

    // av = 0.95676251*1 + 0.04233008*1 + 0.00089794*(5/6) + 0.00000951*0.5
    // av = 0.95676251 + 0.04233008 + 0.00074828 + 0.00000476 = 0.99984563
    double av = complex_eval.GetAvailability(data_placement::RandomPlacementStrategy(2, 2, 4, 1, 1, 2, true));
    EXPECT_NEAR(av, 0.99984563, 1e-7);
}

} // namespace reliability

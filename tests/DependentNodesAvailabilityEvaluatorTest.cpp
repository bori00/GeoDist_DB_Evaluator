#include <gtest/gtest.h>
#include "DependentNodesAvailabilityEvaluator.h"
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

    DependentNodesAvailabilityEvaluator evaluator{
        transient_failure_rate, mttr,
        az_failure_rate, mttr_az,
        region_failure_rate, mttr_region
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

    auto dist_convoluted = DependentNodesAvailabilityEvaluator::ConvoluteProbabilityDistributions(dist, count);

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
    DependentNodesAvailabilityEvaluator::ApplyGlobalFailureRisk(dist, prob_global);
    double sum = std::accumulate(dist.begin(), dist.end(), 0.0);
    EXPECT_NEAR(sum, 1.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, ApplyGlobalFailureRisk_TotalFailure) {
    std::vector<double> dist = {0.9, 0.05, 0.03, 0.02};
    double prob_global = 1.0;

    DependentNodesAvailabilityEvaluator::ApplyGlobalFailureRisk(dist, prob_global);
    EXPECT_NEAR(dist[3], 1.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_PerfectScenario) {
    DependentNodesAvailabilityEvaluator perfect_evaluator{0, 0, 0, 0, 0, 0};
    // 1 region, 1 AZ, 4 nodes, 1 shard, 0 losable, 1 replica
    double av = perfect_evaluator.GetAvailability(1, 1, 4, 1, 0, 1, false);
    EXPECT_DOUBLE_EQ(av, 1.0);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalRegionFailure) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesAvailabilityEvaluator failing_evaluator{0, 0, 0, 0, 1e10, 0.01};
    double av = failing_evaluator.GetAvailability(1, 1, 4, 1, 0, 1, false);
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalRegionFailure_2) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesAvailabilityEvaluator failing_evaluator{0, 0, 0, 0, 2, 100};
    double av = failing_evaluator.GetAvailability(1, 1, 4, 1, 0, 1, false);
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalAZFailure) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesAvailabilityEvaluator failing_evaluator{0, 0, 1e10, 0.1, 0, 0};
    double av = failing_evaluator.GetAvailability(1, 1, 4, 1, 0, 1, false);
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

    TEST_F(DependentNodesAvailabilityEvaluatorTest, GetAvailability_TotalAZFailure_2) {
    // Extreme case: global failure is 100%
    // If region failure rate is very high
    DependentNodesAvailabilityEvaluator failing_evaluator{0, 0, 2, 100, 0, 0};
    double av = failing_evaluator.GetAvailability(1, 1, 4, 1, 0, 1, false);
    // Should be 0.0 (or very close to it)
    EXPECT_NEAR(av, 0.0, 1e-9);
}

} // namespace reliability

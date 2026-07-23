#include <gtest/gtest.h>
#include "latency_utils.h"
#include <memory>
#include <vector>
#include <cmath>

namespace performance::utils {

TEST(LatencyUtilsTest, ConstantLatencyAndConstantAbortRateTest) {
    auto success_latency = std::make_shared<ConstantLatency>(100.0);
    auto abort_latency = std::make_shared<ConstantLatency>(50.0);
    auto abort_rate = std::make_shared<AbortRate>(0.3);

    // Expected total runtime distribution:
    // P_reach_1 = 1.0 (>= 0.001) -> success on 1st attempt: P_1 = 1.0 * 0.7 = 0.7. Latency = 100.0.
    // P_reach_2 = 0.3 (>= 0.001) -> success on 2nd attempt: P_2 = 0.3 * 0.7 = 0.21. Latency = 150.0.
    // P_reach_3 = 0.09 (>= 0.001) -> success on 3rd attempt: P_3 = 0.09 * 0.7 = 0.063. Latency = 200.0.
    // P_reach_4 = 0.027 (>= 0.001) -> success on 4th attempt: P_4 = 0.027 * 0.7 = 0.0189. Latency = 250.0.
    // P_reach_5 = 0.0081 (>= 0.001) -> success on 5th attempt: P_5 = 0.0081 * 0.7 = 0.00567. Latency = 300.0.
    // P_reach_6 = 0.00243 (>= 0.001) -> success on 6th attempt: P_6 = 0.00243 * 0.7 = 0.001701. Latency = 350.0.
    // P_reach_7 = 0.000729 (< 0.001) -> loop terminates.
    //
    // Sum of collected probabilities = 0.7 + 0.21 + 0.063 + 0.0189 + 0.00567 + 0.001701 = 0.999271.
    // Normalized probabilities:
    // - Latency 100.0: 0.7 / 0.999271 = 0.70051067
    // - Latency 150.0: 0.21 / 0.999271 = 0.21015320
    // - Latency 200.0: 0.063 / 0.999271 = 0.06304596
    // - Latency 250.0: 0.0189 / 0.999271 = 0.01891379
    // - Latency 300.0: 0.00567 / 0.999271 = 0.00567414
    // - Latency 350.0: 0.001701 / 0.999271 = 0.00170224

    DistributionOfLatency total_runtime_dist = CalculateExpectedTotalRuntimeWithRetries(
        success_latency, abort_latency, abort_rate
    );

    const auto& dist = total_runtime_dist.GetDistribution();
    ASSERT_EQ(dist.size(), 6);

    EXPECT_DOUBLE_EQ(dist[0].value, 100.0);
    EXPECT_NEAR(dist[0].prob, 0.70051067, 1e-6);

    EXPECT_DOUBLE_EQ(dist[1].value, 150.0);
    EXPECT_NEAR(dist[1].prob, 0.21015320, 1e-6);

    EXPECT_DOUBLE_EQ(dist[2].value, 200.0);
    EXPECT_NEAR(dist[2].prob, 0.06304596, 1e-6);

    EXPECT_DOUBLE_EQ(dist[3].value, 250.0);
    EXPECT_NEAR(dist[3].prob, 0.01891379, 1e-6);

    EXPECT_DOUBLE_EQ(dist[4].value, 300.0);
    EXPECT_NEAR(dist[4].prob, 0.00567414, 1e-6);

    EXPECT_DOUBLE_EQ(dist[5].value, 350.0);
    EXPECT_NEAR(dist[5].prob, 0.00170224, 1e-6);
}

TEST(LatencyUtilsTest, AttemptSpecificAbortRateTest) {
    auto success_latency = std::make_shared<ConstantLatency>(100.0);
    auto abort_latency = std::make_shared<ConstantLatency>(50.0);
    auto abort_rate = std::make_shared<AbortRate>(std::vector<double>{0.5, 0.2, 0.0});

    // P_reach_1 = 1.0 (>= 0.001) -> success on 1st attempt: P_1 = 1.0 * 0.5 = 0.5. Latency = 100.0.
    // P_reach_2 = 0.5 (>= 0.001) -> success on 2nd attempt: P_2 = 0.5 * 0.8 = 0.4. Latency = 150.0.
    // P_reach_3 = 0.1 (>= 0.001) -> success on 3rd attempt: P_3 = 0.1 * (1 - 0.0) = 0.1. Latency = 200.0.
    // P_reach_4 = 0.0 (< 0.001) -> loop terminates.
    //
    // Sum of collected probabilities = 0.5 + 0.4 + 0.1 = 1.0.

    DistributionOfLatency total_runtime_dist = CalculateExpectedTotalRuntimeWithRetries(
        success_latency, abort_latency, abort_rate
    );

    const auto& dist = total_runtime_dist.GetDistribution();
    ASSERT_EQ(dist.size(), 3);

    EXPECT_DOUBLE_EQ(dist[0].value, 100.0);
    EXPECT_DOUBLE_EQ(dist[0].prob, 0.5);

    EXPECT_DOUBLE_EQ(dist[1].value, 150.0);
    EXPECT_DOUBLE_EQ(dist[1].prob, 0.4);

    EXPECT_DOUBLE_EQ(dist[2].value, 200.0);
    EXPECT_DOUBLE_EQ(dist[2].prob, 0.1);
}

TEST(LatencyUtilsTest, LatencyDistributionInputTest) {
    auto success_latency = std::make_shared<DistributionOfLatency>(std::vector<ValueAndProb<double>>{
        {10.0, 0.4}, {20.0, 0.6}
    });
    auto abort_latency = std::make_shared<ConstantLatency>(30.0);
    auto abort_rate = std::make_shared<AbortRate>(0.5);

    // P_reach_1 = 1.0 (>= 0.001) -> success on 1st attempt (P = 0.5):
    //   - Latency 10.0: prob 0.4 * 0.5 = 0.2
    //   - Latency 20.0: prob 0.6 * 0.5 = 0.3
    // P_reach_2 = 0.5 (>= 0.001) -> success on 2nd attempt (P = 0.25):
    //   - Latency 40.0: prob 0.4 * 0.25 = 0.1
    //   - Latency 50.0: prob 0.6 * 0.25 = 0.15
    // P_reach_3 = 0.25 (>= 0.001) -> success on 3rd attempt (P = 0.125):
    //   - Latency 70.0: prob 0.4 * 0.125 = 0.05
    //   - Latency 80.0: prob 0.6 * 0.125 = 0.075
    // P_reach_4 = 0.125 (>= 0.001) -> success on 4th attempt (P = 0.0625):
    //   - Latency 100.0: prob 0.025
    //   - Latency 110.0: prob 0.0375
    // P_reach_5 = 0.0625 (>= 0.001) -> success on 5th attempt (P = 0.03125):
    //   - Latency 130.0: prob 0.0125
    //   - Latency 140.0: prob 0.01875
    // P_reach_6 = 0.03125 (>= 0.001) -> success on 6th attempt (P = 0.015625):
    //   - Latency 160.0: prob 0.00625
    //   - Latency 170.0: prob 0.009375
    // P_reach_7 = 0.015625 (>= 0.001) -> success on 7th attempt (P = 0.0078125):
    //   - Latency 190.0: prob 0.003125
    //   - Latency 200.0: prob 0.0046875
    // P_reach_8 = 0.0078125 (>= 0.001) -> success on 8th attempt (P = 0.00390625):
    //   - Latency 220.0: prob 0.0015625
    //   - Latency 230.0: prob 0.00234375
    // P_reach_9 = 0.00390625 (>= 0.001) -> success on 9th attempt (P = 0.001953125):
    //   - Latency 250.0: prob 0.00078125
    //   - Latency 260.0: prob 0.001171875
    // P_reach_10 = 0.001953125 (>= 0.001) -> success on 10th attempt (P = 0.0009765625):
    //   - Latency 280.0: prob 0.000390625
    //   - Latency 290.0: prob 0.0005859375
    // P_reach_11 = 0.0009765625 (< 0.001) -> terminates.
    //
    // Sum of collected success probabilities = sum_{i=1}^{10} 0.5^i = 1 - 0.5^10 = 1023 / 1024 = 0.9990234375.

    DistributionOfLatency total_runtime_dist = CalculateExpectedTotalRuntimeWithRetries(
        success_latency, abort_latency, abort_rate
    );

    const auto& dist = total_runtime_dist.GetDistribution();
    ASSERT_EQ(dist.size(), 20);

    double total_prob = 1023.0 / 1024.0;
    // Check first couple of values
    EXPECT_DOUBLE_EQ(dist[0].value, 10.0);
    EXPECT_NEAR(dist[0].prob, 0.2 / total_prob, 1e-6);

    EXPECT_DOUBLE_EQ(dist[1].value, 20.0);
    EXPECT_NEAR(dist[1].prob, 0.3 / total_prob, 1e-6);

    EXPECT_DOUBLE_EQ(dist[2].value, 40.0);
    EXPECT_NEAR(dist[2].prob, 0.1 / total_prob, 1e-6);
}

TEST(LatencyUtilsTest, AlwaysAbortsReturnsInfTest) {
    auto success_latency = std::make_shared<ConstantLatency>(100.0);
    auto abort_latency = std::make_shared<ConstantLatency>(50.0);
    auto abort_rate = std::make_shared<AbortRate>(1.0);

    DistributionOfLatency dist = CalculateExpectedTotalRuntimeWithRetries(success_latency, abort_latency, abort_rate);
    const auto& distribution = dist.GetDistribution();
    ASSERT_EQ(distribution.size(), 1);
    EXPECT_TRUE(std::isinf(distribution[0].value));
    EXPECT_DOUBLE_EQ(distribution[0].prob, 1.0);
}

TEST(LatencyUtilsTest, CustomMaxRetriesTest) {
    auto success_latency = std::make_shared<ConstantLatency>(100.0);
    auto abort_latency = std::make_shared<ConstantLatency>(50.0);
    auto abort_rate = std::make_shared<AbortRate>(0.5);

    // With max_retries = 2, it limits iterations to 2 attempts:
    // Attempt 1: prob = 0.5, latency = 100.0
    // Attempt 2: prob = 0.25, latency = 150.0
    // Remaining prob (0.25) -> infinity
    DistributionOfLatency dist = CalculateExpectedTotalRuntimeWithRetries(
        success_latency, abort_latency, abort_rate, 10.0, 2);
    const auto& distribution = dist.GetDistribution();
    ASSERT_EQ(distribution.size(), 3);

    EXPECT_DOUBLE_EQ(distribution[0].value, 100.0);
    EXPECT_DOUBLE_EQ(distribution[0].prob, 0.5);

    EXPECT_DOUBLE_EQ(distribution[1].value, 150.0);
    EXPECT_DOUBLE_EQ(distribution[1].prob, 0.25);

    EXPECT_TRUE(std::isinf(distribution[2].value));
    EXPECT_DOUBLE_EQ(distribution[2].prob, 0.25);
}

TEST(LatencyUtilsTest, NullInputsThrowTest) {
    auto success_latency = std::make_shared<ConstantLatency>(100.0);
    auto abort_latency = std::make_shared<ConstantLatency>(50.0);
    auto abort_rate = std::make_shared<AbortRate>(0.3);

    EXPECT_THROW({
        CalculateExpectedTotalRuntimeWithRetries(nullptr, abort_latency, abort_rate);
    }, std::invalid_argument);

    EXPECT_THROW({
        CalculateExpectedTotalRuntimeWithRetries(success_latency, nullptr, abort_rate);
    }, std::invalid_argument);

    EXPECT_THROW({
        CalculateExpectedTotalRuntimeWithRetries(success_latency, abort_latency, nullptr);
    }, std::invalid_argument);
}

TEST(LatencyUtilsTest, CalculateMaxLatencyDistributionTest) {
    // Intuitively:
    // If we have two independent conflict events:
    // - Event 1: latency = 2.0, probability = 0.3
    // - Event 2: latency = 3.0, probability = 0.2
    //
    // The maximum latency is:
    // - 3.0 if Event 2 occurs -> prob = 0.2
    // - 2.0 if Event 2 does not occur, but Event 1 does -> prob = (1 - 0.2) * 0.3 = 0.24
    // - 0.0 if neither Event occurs -> prob = (1 - 0.2) * (1 - 0.3) = 0.8 * 0.7 = 0.56
    std::vector<ValueAndProb<double>> events = {
        {2.0, 0.3},
        {3.0, 0.2}
    };

    auto distribution = CalculateLatencyDistributionFromSetOfExclusiveEvents(events);

    ASSERT_EQ(distribution.size(), 3);

    // Grouped and sorted in descending order
    EXPECT_DOUBLE_EQ(distribution[0].value, 3.0);
    EXPECT_DOUBLE_EQ(distribution[0].prob, 0.2);

    EXPECT_DOUBLE_EQ(distribution[1].value, 2.0);
    EXPECT_DOUBLE_EQ(distribution[1].prob, 0.24);

    EXPECT_DOUBLE_EQ(distribution[2].value, 0.0);
    EXPECT_DOUBLE_EQ(distribution[2].prob, 0.56);
}

TEST(LatencyUtilsTest, ConvolveLatencyDistributionsTest) {
    std::vector<ValueAndProb<double>> dist_A = {
        {10.0, 0.4},
        {20.0, 0.6}
    };
    std::vector<ValueAndProb<double>> dist_B = {
        {5.0, 0.3},
        {15.0, 0.7}
    };

    auto convolved = ConvolveLatencyDistributions(dist_A, dist_B);
    const auto& dist = convolved.GetDistribution();

    // Combinations:
    // - 10 + 5 = 15: prob = 0.4 * 0.3 = 0.12
    // - 10 + 15 = 25: prob = 0.4 * 0.7 = 0.28
    // - 20 + 5 = 25: prob = 0.6 * 0.3 = 0.18 -> Total 25: 0.28 + 0.18 = 0.46
    // - 20 + 15 = 35: prob = 0.6 * 0.7 = 0.42
    ASSERT_EQ(dist.size(), 3);
    EXPECT_DOUBLE_EQ(dist[0].value, 15.0);
    EXPECT_DOUBLE_EQ(dist[0].prob, 0.12);
    EXPECT_DOUBLE_EQ(dist[1].value, 25.0);
    EXPECT_DOUBLE_EQ(dist[1].prob, 0.46);
    EXPECT_DOUBLE_EQ(dist[2].value, 35.0);
    EXPECT_DOUBLE_EQ(dist[2].prob, 0.42);
}

TEST(LatencyUtilsTest, UnifyLatencyDistributionsTest) {
    EXPECT_THROW({
        UnifyLatencyDistributions({});
    }, std::invalid_argument);

    DistributionOfLatency dist1(std::vector<ValueAndProb<double>>{{10.0, 1.0}});
    EXPECT_THROW({
        UnifyLatencyDistributions({{dist1, 0.0}});
    }, std::runtime_error);

    DistributionOfLatency dist2(std::vector<ValueAndProb<double>>{{20.0, 1.0}});
    
    std::vector<ValueAndProb<DistributionOfLatency>> inputs = {
        {dist1, 0.3},
        {dist2, 0.5}
    };

    auto unified = UnifyLatencyDistributions(inputs);
    const auto& dist = unified.GetDistribution();

    ASSERT_EQ(dist.size(), 2);
    EXPECT_DOUBLE_EQ(dist[0].value, 10.0);
    EXPECT_DOUBLE_EQ(dist[0].prob, 0.375);
    EXPECT_DOUBLE_EQ(dist[1].value, 20.0);
    EXPECT_DOUBLE_EQ(dist[1].prob, 0.625);
}

TEST(LatencyUtilsTest, GetConflictProbabilityForNTransactionsTest) {
    // 1. p = 0.0
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(0.0, 0.5), 0.0, 1e-9);
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(0.0, 2.0), 0.0, 1e-9);

    // 2. p = 1.0
    // N < 1: N = 0.5 -> 1 - (1 - 0.5 + 0.5 * (1 - 1.0)) = 0.5
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(1.0, 0.5), 0.5, 1e-9);
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(1.0, 2.0), 1.0, 1e-9);

    // 3. p = 0.5 (middle)
    // N < 1: N = 0.5 -> under power formula: 1 - (1 - 0.5)^0.5 = 1 - sqrt(0.5) ~ 0.2928932188
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(0.5, 0.5), 0.2928932188134525, 1e-9);
    // N >= 1: N = 2.0 -> 1 - 0.5^2 = 1 - 0.25 = 0.75
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(0.5, 2.0), 0.75, 1e-9);
    
    // N = 0.0
    EXPECT_NEAR(GetConflictProbabilityForNTransactions(0.5, 0.0), 0.0, 1e-9);
}

TEST(LatencyUtilsTest, GetNoConflictProbabilityForNTransactionsTest) {
    // 1. p = 0.0
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(0.0, 0.5), 1.0, 1e-9);
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(0.0, 2.0), 1.0, 1e-9);

    // 2. p = 1.0
    // N < 1: N = 0.5 -> 1 - 0.5 + 0.5 * (1 - 1.0) = 0.5
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(1.0, 0.5), 0.5, 1e-9);
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(1.0, 2.0), 0.0, 1e-9);

    // 3. p = 0.5 (middle)
    // N < 1: N = 0.5 -> under power formula: (1 - 0.5)^0.5 = sqrt(0.5) ~ 0.7071067812
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(0.5, 0.5), 0.7071067811865475, 1e-9);
    // N >= 1: N = 2.0 -> 0.5^2 = 0.25
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(0.5, 2.0), 0.25, 1e-9);

    // N = 0.0
    EXPECT_NEAR(GetNoConflictProbabilityForNTransactions(0.5, 0.0), 1.0, 1e-9);
}

} // namespace performance::utils

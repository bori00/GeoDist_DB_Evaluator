#include <gtest/gtest.h>
#include "LatencyAndAbortEstimator.h"
#include <cmath>
#include <limits>

namespace performance {

TEST(DistributionOfLatencyTest, CalculatesPercentilesCorrectly) {
    // Construct values and probabilities
    // Value: 10 (30%), 20 (40%), 30 (30%)
    std::vector<ValueAndProb<double>> vps = {
        ValueAndProb<double>(20.0, 0.4),
        ValueAndProb<double>(10.0, 0.3),
        ValueAndProb<double>(30.0, 0.3)
    };

    DistributionOfLatency dist(vps);

    // Assert precalculated percentiles
    // 25th percentile: cumulative prob up to 10 is 0.3 >= 0.25 -> 10.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.25), 10.0);

    // 50th percentile: cumulative prob up to 10 is 0.3 < 0.5. Up to 20 is 0.7 >= 0.5 -> 20.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.50), 20.0);

    // 75th percentile: cumulative prob up to 20 is 0.7 < 0.75. Up to 30 is 1.0 >= 0.75 -> 30.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.75), 30.0);

    // 90th percentile: cumulative prob up to 30 is 1.0 >= 0.9 -> 30.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.90), 30.0);

    // 99th percentile: -> 30.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.99), 30.0);

    // 100th percentile (1.0): -> 30.0
    EXPECT_DOUBLE_EQ(dist.GetPercentile(1.0), 30.0);
}

TEST(DistributionOfLatencyTest, ThrowsOnInvalidPercentileBoundary) {
    std::vector<ValueAndProb<double>> vps = {
        ValueAndProb<double>(10.0, 1.0)
    };
    DistributionOfLatency dist(vps);

    EXPECT_THROW({
        dist.GetPercentile(0.10); // not in kPercentileBoundaries
    }, std::invalid_argument);
}

TEST(DistributionOfLatencyTest, FiltersOutZeroAndNormalizes) {
    std::vector<ValueAndProb<double>> vps = {
        {0.0, 0.4},
        {100.0, 0.2},
        {200.0, 0.4}
    };
    DistributionOfLatency dist(vps);
    auto filtered = dist.FilterOutZeroAndNormalize(50.0);
    auto dist_vals = filtered.GetDistribution();
    ASSERT_EQ(dist_vals.size(), 2);
    EXPECT_DOUBLE_EQ(dist_vals[0].value, 100.0);
    EXPECT_NEAR(dist_vals[0].prob, 0.2 / 0.6, 1e-9);
    EXPECT_DOUBLE_EQ(dist_vals[1].value, 200.0);
    EXPECT_NEAR(dist_vals[1].prob, 0.4 / 0.6, 1e-9);
}

TEST(DistributionOfLatencyTest, FiltersOutZeroAndNormalizesFallback) {
    std::vector<ValueAndProb<double>> vps = {
        {0.0, 1.0}
    };
    DistributionOfLatency dist(vps);
    auto filtered = dist.FilterOutZeroAndNormalize(50.0);
    auto dist_vals = filtered.GetDistribution();
    ASSERT_EQ(dist_vals.size(), 1);
    EXPECT_DOUBLE_EQ(dist_vals[0].value, 50.0);
    EXPECT_DOUBLE_EQ(dist_vals[0].prob, 1.0);
}

TEST(DistributionOfLatencyTest, NormalizeTest) {
    std::vector<ValueAndProb<double>> vps = {
        {10.0, 0.2},
        {20.0, 0.3}
    };
    DistributionOfLatency dist(vps);
    auto normalized = dist.Normalize();
    auto dist_vals = normalized.GetDistribution();
    ASSERT_EQ(dist_vals.size(), 2);
    EXPECT_DOUBLE_EQ(dist_vals[0].value, 10.0);
    EXPECT_NEAR(dist_vals[0].prob, 0.4, 1e-9);
    EXPECT_DOUBLE_EQ(dist_vals[1].value, 20.0);
    EXPECT_NEAR(dist_vals[1].prob, 0.6, 1e-9);
}

TEST(DistributionOfLatencyTest, NormalizeThrowsOnZeroTotalProbTest) {
    std::vector<ValueAndProb<double>> vps = {
        {10.0, 0.0},
        {20.0, 0.0}
    };
    DistributionOfLatency dist(vps);
    EXPECT_THROW({
        dist.Normalize();
    }, std::runtime_error);
}

TEST(DistributionOfLatencyTest, GetAverageTest) {
    std::vector<ValueAndProb<double>> vps = {
        ValueAndProb<double>(20.0, 0.4),
        ValueAndProb<double>(10.0, 0.3),
        ValueAndProb<double>(30.0, 0.3)
    };
    DistributionOfLatency dist(vps);
    EXPECT_DOUBLE_EQ(dist.GetAverage(), 20.0);
}

TEST(DistributionOfLatencyTest, GetAverageInfTest) {
    std::vector<ValueAndProb<double>> vps = {
        ValueAndProb<double>(std::numeric_limits<double>::infinity(), 1.0)
    };
    DistributionOfLatency dist(vps);
    EXPECT_TRUE(std::isinf(dist.GetAverage()));
}

TEST(DistributionOfLatencyTest, FiltersOutInfinityAndNormalizes) {
    std::vector<ValueAndProb<double>> vps = {
        {10.0, 0.4},
        {20.0, 0.4},
        {std::numeric_limits<double>::infinity(), 0.2}
    };
    DistributionOfLatency dist(vps);
    auto filtered = dist.FilterOutValueAndNormalize(std::numeric_limits<double>::infinity(), 50.0);
    auto dist_vals = filtered.GetDistribution();
    ASSERT_EQ(dist_vals.size(), 2);
    EXPECT_DOUBLE_EQ(dist_vals[0].value, 10.0);
    EXPECT_NEAR(dist_vals[0].prob, 0.5, 1e-9);
    EXPECT_DOUBLE_EQ(dist_vals[1].value, 20.0);
    EXPECT_NEAR(dist_vals[1].prob, 0.5, 1e-9);
}

}


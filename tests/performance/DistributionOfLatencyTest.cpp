#include <gtest/gtest.h>
#include "LatencyEstimator.h"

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

}

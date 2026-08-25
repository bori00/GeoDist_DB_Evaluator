#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/TrendAnalysis.h"

using sim_core::DataPoint;
using sim_core::aggregate_into_time_buckets;
using sim_core::is_significantly_increasing_time_aware;

namespace {

// ---------------------------------------------------------------------------
// aggregate_into_time_buckets
// ---------------------------------------------------------------------------

TEST(AggregateIntoTimeBuckets, EmptyInputReturnsEmpty) {
    EXPECT_TRUE(aggregate_into_time_buckets({}, 100.0).empty());
}

TEST(AggregateIntoTimeBuckets, NonPositiveBucketSizeReturnsEmpty) {
    std::vector<DataPoint> data{{0.0, 1.0}, {50.0, 2.0}};
    EXPECT_TRUE(aggregate_into_time_buckets(data, 0.0).empty());
    EXPECT_TRUE(aggregate_into_time_buckets(data, -100.0).empty());
}

TEST(AggregateIntoTimeBuckets, BucketTimestampIsMidpointNotSampleMean) {
    // Two samples both land in bucket 0 ([0, 100)). The emitted timestamp must be
    // the bucket midpoint (50.0), not the mean of the sample timestamps (15.0).
    std::vector<DataPoint> data{{10.0, 4.0}, {20.0, 6.0}};
    auto out = aggregate_into_time_buckets(data, 100.0);

    ASSERT_EQ(out.size(), 1u);
    EXPECT_DOUBLE_EQ(out[0].timestamp, 50.0);
    EXPECT_DOUBLE_EQ(out[0].value, 5.0);
}

TEST(AggregateIntoTimeBuckets, GroupsByFloorDivisionAndAveragesPerBucket) {
    std::vector<DataPoint> data{
        {0.0, 1.0}, {99.999, 3.0},   // bucket 0 -> mean 2.0, midpoint 50.0
        {100.0, 10.0},               // bucket 1 -> mean 10.0, midpoint 150.0
        {250.0, 4.0}, {299.0, 8.0},  // bucket 2 -> mean 6.0, midpoint 250.0
    };
    auto out = aggregate_into_time_buckets(data, 100.0);

    ASSERT_EQ(out.size(), 3u);
    EXPECT_DOUBLE_EQ(out[0].timestamp, 50.0);
    EXPECT_DOUBLE_EQ(out[0].value, 2.0);
    EXPECT_DOUBLE_EQ(out[1].timestamp, 150.0);
    EXPECT_DOUBLE_EQ(out[1].value, 10.0);
    EXPECT_DOUBLE_EQ(out[2].timestamp, 250.0);
    EXPECT_DOUBLE_EQ(out[2].value, 6.0);
}

TEST(AggregateIntoTimeBuckets, OutputIsOrderedByBucketIndexRegardlessOfInputOrder) {
    std::vector<DataPoint> data{{500.0, 1.0}, {50.0, 2.0}, {250.0, 3.0}};
    auto out = aggregate_into_time_buckets(data, 100.0);

    ASSERT_EQ(out.size(), 3u);
    EXPECT_DOUBLE_EQ(out[0].timestamp, 50.0);
    EXPECT_DOUBLE_EQ(out[1].timestamp, 250.0);
    EXPECT_DOUBLE_EQ(out[2].timestamp, 550.0);
}

TEST(AggregateIntoTimeBuckets, EmptyBucketsAreSkippedNotZeroFilled) {
    // Nothing in buckets 1..8; the gap must simply be absent from the output.
    std::vector<DataPoint> data{{10.0, 1.0}, {950.0, 5.0}};
    auto out = aggregate_into_time_buckets(data, 100.0);

    ASSERT_EQ(out.size(), 2u);
    EXPECT_DOUBLE_EQ(out[0].timestamp, 50.0);
    EXPECT_DOUBLE_EQ(out[1].timestamp, 950.0);
}

// ---------------------------------------------------------------------------
// is_significantly_increasing_time_aware
// ---------------------------------------------------------------------------

TEST(IsSignificantlyIncreasing, RequiresAtLeastThreePoints) {
    EXPECT_FALSE(is_significantly_increasing_time_aware({}));
    EXPECT_FALSE(is_significantly_increasing_time_aware({{0.0, 0.0}}));
    EXPECT_FALSE(is_significantly_increasing_time_aware({{0.0, 0.0}, {1.0, 100.0}}));
}

TEST(IsSignificantlyIncreasing, IdenticalTimestampsGiveZeroVarianceAndReturnFalse) {
    // den == 0.0 branch: no spread in t, slope undefined.
    std::vector<DataPoint> data{{5.0, 1.0}, {5.0, 2.0}, {5.0, 3.0}};
    EXPECT_FALSE(is_significantly_increasing_time_aware(data));
}

TEST(IsSignificantlyIncreasing, FlatSeriesIsNotIncreasing) {
    std::vector<DataPoint> data{{0.0, 7.0}, {100.0, 7.0}, {200.0, 7.0}, {300.0, 7.0}};
    EXPECT_FALSE(is_significantly_increasing_time_aware(data));
}

TEST(IsSignificantlyIncreasing, DecreasingSeriesIsNotIncreasing) {
    std::vector<DataPoint> data{{0.0, 10.0}, {100.0, 8.0}, {200.0, 6.0}, {300.0, 4.0}};
    EXPECT_FALSE(is_significantly_increasing_time_aware(data));
}

TEST(IsSignificantlyIncreasing, PerfectPositiveFitShortCircuitsOnZeroStandardError) {
    // se_beta1 == 0.0 branch: exact line, positive slope -> true without a t-test.
    std::vector<DataPoint> data{{0.0, 0.0}, {100.0, 1.0}, {200.0, 2.0}, {300.0, 3.0}};
    EXPECT_TRUE(is_significantly_increasing_time_aware(data));
}

TEST(IsSignificantlyIncreasing, NoisyButStrongUpwardTrendIsDetected) {
    std::vector<DataPoint> data{
        {0.0, 1.0}, {100.0, 2.2}, {200.0, 2.9}, {300.0, 4.3},
        {400.0, 5.1}, {500.0, 5.8}, {600.0, 7.2}, {700.0, 8.1},
    };
    EXPECT_TRUE(is_significantly_increasing_time_aware(data));
}

TEST(IsSignificantlyIncreasing, WeakUpwardDriftSwampedByNoiseIsNotSignificant) {
    // Slight positive slope, large residuals -> t-statistic below the critical value.
    std::vector<DataPoint> data{
        {0.0, 5.0}, {100.0, 1.0}, {200.0, 9.0}, {300.0, 2.0},
        {400.0, 8.0}, {500.0, 3.0}, {600.0, 7.0}, {700.0, 5.2},
    };
    EXPECT_FALSE(is_significantly_increasing_time_aware(data));
}

// The critical value is a hardcoded approximation that switches on the degrees
// of freedom (df = n - 2): 1.73 for df > 10, else 2.0. These two cases pin that
// branch, since a change to it would silently move every convergence decision.
TEST(IsSignificantlyIncreasing, CriticalValueBranchIsDrivenByDegreesOfFreedom) {
    auto t_stat_of = [](const std::vector<DataPoint>& data) {
        size_t n = data.size();
        double sum_t = 0.0, sum_x = 0.0;
        for (const auto& pt : data) { sum_t += pt.timestamp; sum_x += pt.value; }
        double mean_t = sum_t / n, mean_x = sum_x / n;
        double num = 0.0, den = 0.0;
        for (const auto& pt : data) {
            num += (pt.timestamp - mean_t) * (pt.value - mean_x);
            den += (pt.timestamp - mean_t) * (pt.timestamp - mean_t);
        }
        double beta1 = num / den;
        double rss = 0.0;
        for (const auto& pt : data) {
            double pred = mean_x + beta1 * (pt.timestamp - mean_t);
            rss += (pt.value - pred) * (pt.value - pred);
        }
        double df = static_cast<double>(n - 2);
        return beta1 / std::sqrt((rss / df) / den);
    };

    // 13 points -> df = 11 > 10 -> critical value 1.73.
    std::vector<DataPoint> many;
    for (int i = 0; i < 13; ++i) {
        many.push_back({static_cast<double>(i) * 100.0, static_cast<double>(i) + (i % 3) * 1.4});
    }
    const double t_many = t_stat_of(many);
    ASSERT_GT(t_many, 1.73);
    ASSERT_LT(t_many, 20.0);
    EXPECT_TRUE(is_significantly_increasing_time_aware(many));
    EXPECT_GT(many.size() - 2, 10u);

    // 5 points -> df = 3 <= 10 -> stricter critical value 2.0.
    std::vector<DataPoint> few{{0.0, 1.0}, {100.0, 3.0}, {200.0, 2.0}, {300.0, 4.4}, {400.0, 3.6}};
    const double t_few = t_stat_of(few);
    EXPECT_EQ(is_significantly_increasing_time_aware(few), t_few >= 2.0);
}

TEST(IsSignificantlyIncreasing, AlphaArgumentIsAcceptedButDoesNotChangeTheOutcome) {
    // The alpha parameter is vestigial: the critical value is hardcoded. Pinned
    // here so a future change to honour alpha is a deliberate, visible decision.
    std::vector<DataPoint> data{
        {0.0, 1.0}, {100.0, 2.2}, {200.0, 2.9}, {300.0, 4.3}, {400.0, 5.1},
    };
    EXPECT_EQ(is_significantly_increasing_time_aware(data, 0.05),
              is_significantly_increasing_time_aware(data, 0.4999));
}

// ---------------------------------------------------------------------------
// Composition: the pipeline the simulators actually run.
// ---------------------------------------------------------------------------

TEST(TrendAnalysisPipeline, BucketingSmoothsNoiseThatWouldOtherwiseHideATrend) {
    // Dense noisy samples with a clear upward drift, bucketed then tested --
    // this is exactly what the stability check does each tick.
    std::vector<DataPoint> raw;
    for (int i = 0; i < 200; ++i) {
        double t = static_cast<double>(i) * 25.0;      // 0 .. 4975 ms
        double trend = t * 0.002;                       // +10 ms over the window
        double noise = ((i % 7) - 3) * 0.5;
        raw.push_back({t, trend + noise});
    }
    auto bucketed = aggregate_into_time_buckets(raw, 100.0);
    EXPECT_EQ(bucketed.size(), 50u);
    EXPECT_TRUE(is_significantly_increasing_time_aware(bucketed));
}

TEST(TrendAnalysisPipeline, SteadyStateSeriesIsReportedStable) {
    std::vector<DataPoint> raw;
    for (int i = 0; i < 200; ++i) {
        double t = static_cast<double>(i) * 25.0;
        double noise = ((i % 5) - 2) * 0.75;
        raw.push_back({t, 12.0 + noise});
    }
    auto bucketed = aggregate_into_time_buckets(raw, 100.0);
    EXPECT_FALSE(is_significantly_increasing_time_aware(bucketed));
}

}  // namespace

#include <gtest/gtest.h>

#include <vector>

#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/Statistics.h"

using sim_core::CalculatePercentileSorted;
using sim_core::ComputePercentileSet;
using sim_core::PercentileSet;

namespace {

// ---------------------------------------------------------------------------
// CalculatePercentileSorted
// ---------------------------------------------------------------------------

TEST(CalculatePercentileSorted, EmptyInputReturnsSentinel) {
    std::vector<double> empty;
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(empty, 50.0), -1.0);
}

TEST(CalculatePercentileSorted, SingleElementIsEveryPercentile) {
    std::vector<double> one{42.0};
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(one, 0.0), 42.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(one, 50.0), 42.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(one, 100.0), 42.0);
}

TEST(CalculatePercentileSorted, ClampsOutOfRangePercentiles) {
    std::vector<double> v{1.0, 2.0, 3.0, 4.0};
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, -10.0), 1.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 0.0), 1.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 100.0), 4.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 150.0), 4.0);
}

TEST(CalculatePercentileSorted, RanksOverSizeMinusOneNotSize) {
    // rank = (pct/100) * (n - 1). With n = 5, p50 -> rank 2.0 -> exactly v[2].
    std::vector<double> v{10.0, 20.0, 30.0, 40.0, 50.0};
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 50.0), 30.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 25.0), 20.0);
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 75.0), 40.0);
}

TEST(CalculatePercentileSorted, InterpolatesLinearlyBetweenNeighbours) {
    // n = 4, p50 -> rank 1.5 -> midway between v[1] and v[2].
    std::vector<double> v{0.0, 10.0, 20.0, 30.0};
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(v, 50.0), 15.0);

    // rank 0.9 -> 10% of the way from v[0] to v[1].
    std::vector<double> w{100.0, 200.0, 300.0, 400.0};
    EXPECT_DOUBLE_EQ(CalculatePercentileSorted(w, 30.0), 190.0);
}

TEST(CalculatePercentileSorted, P99OfHundredElementsInterpolatesNearTheTop) {
    std::vector<double> v;
    for (int i = 0; i < 100; ++i) v.push_back(static_cast<double>(i));
    // rank = 0.99 * 99 = 98.01 -> between v[98] and v[99].
    EXPECT_NEAR(CalculatePercentileSorted(v, 99.0), 98.01, 1e-12);
}

// ---------------------------------------------------------------------------
// ComputePercentileSet
// ---------------------------------------------------------------------------

TEST(ComputePercentileSet, EmptyInputYieldsAllSentinels) {
    std::vector<double> empty;
    PercentileSet s = ComputePercentileSet(empty);
    EXPECT_DOUBLE_EQ(s.p25, -1.0);
    EXPECT_DOUBLE_EQ(s.p50, -1.0);
    EXPECT_DOUBLE_EQ(s.p75, -1.0);
    EXPECT_DOUBLE_EQ(s.p90, -1.0);
    EXPECT_DOUBLE_EQ(s.p99, -1.0);
    EXPECT_DOUBLE_EQ(s.p100, -1.0);
}

TEST(ComputePercentileSet, SortsUnorderedInputInPlace) {
    std::vector<double> v{50.0, 10.0, 40.0, 20.0, 30.0};
    PercentileSet s = ComputePercentileSet(v);

    EXPECT_TRUE(std::is_sorted(v.begin(), v.end()));
    EXPECT_DOUBLE_EQ(s.p25, 20.0);
    EXPECT_DOUBLE_EQ(s.p50, 30.0);
    EXPECT_DOUBLE_EQ(s.p75, 40.0);
    EXPECT_DOUBLE_EQ(s.p100, 50.0);
}

TEST(ComputePercentileSet, PercentilesAreMonotonicallyNonDecreasing) {
    std::vector<double> v;
    for (int i = 0; i < 1000; ++i) v.push_back(static_cast<double>((i * 37) % 1000));
    PercentileSet s = ComputePercentileSet(v);

    EXPECT_LE(s.p25, s.p50);
    EXPECT_LE(s.p50, s.p75);
    EXPECT_LE(s.p75, s.p90);
    EXPECT_LE(s.p90, s.p99);
    EXPECT_LE(s.p99, s.p100);
}

TEST(ComputePercentileSet, MatchesTheOriginalInlineLambdaBitForBit) {
    // Reference implementation copied verbatim from the pre-refactor
    // SimulationResult::ComputePercentiles(). Guards against any drift in the
    // extracted version, which would move published latency percentiles.
    auto reference = [](std::vector<double> latencies, double pct) -> double {
        std::sort(latencies.begin(), latencies.end());
        if (latencies.empty()) return -1.0;
        if (pct <= 0.0) return latencies.front();
        if (pct >= 100.0) return latencies.back();
        double rank = (pct / 100.0) * (latencies.size() - 1);
        size_t lower = static_cast<size_t>(std::floor(rank));
        size_t upper = static_cast<size_t>(std::ceil(rank));
        double weight = rank - lower;
        return latencies[lower] * (1.0 - weight) + latencies[upper] * weight;
    };

    for (size_t n : {1u, 2u, 3u, 7u, 64u, 101u, 999u}) {
        std::vector<double> sample;
        for (size_t i = 0; i < n; ++i) {
            sample.push_back(static_cast<double>((i * 8191u) % 4093u) * 0.37);
        }
        std::vector<double> copy = sample;
        PercentileSet s = ComputePercentileSet(copy);

        EXPECT_DOUBLE_EQ(s.p25, reference(sample, 25.0)) << "n = " << n;
        EXPECT_DOUBLE_EQ(s.p50, reference(sample, 50.0)) << "n = " << n;
        EXPECT_DOUBLE_EQ(s.p75, reference(sample, 75.0)) << "n = " << n;
        EXPECT_DOUBLE_EQ(s.p90, reference(sample, 90.0)) << "n = " << n;
        EXPECT_DOUBLE_EQ(s.p99, reference(sample, 99.0)) << "n = " << n;
        EXPECT_DOUBLE_EQ(s.p100, reference(sample, 100.0)) << "n = " << n;
    }
}

// ---------------------------------------------------------------------------
// SimulationStatus
// ---------------------------------------------------------------------------

TEST(SimulationStatus, StringsMatchTheCsvValuesDownstreamToolingExpects) {
    EXPECT_EQ(sim_core::SimulationStatusToString(sim_core::SimulationStatus::NOT_CONVERGED), "NOT_CONVERGED");
    EXPECT_EQ(sim_core::SimulationStatusToString(sim_core::SimulationStatus::CONVERGED), "CONVERGED");
    EXPECT_EQ(sim_core::SimulationStatusToString(sim_core::SimulationStatus::ABORT_SATURATED), "ABORT_SATURATED");
}

TEST(SimulationStatus, EnumeratorOrderIsPinned) {
    // The batch runners and the golden CSVs depend on these underlying values.
    EXPECT_EQ(static_cast<int>(sim_core::SimulationStatus::NOT_CONVERGED), 0);
    EXPECT_EQ(static_cast<int>(sim_core::SimulationStatus::CONVERGED), 1);
    EXPECT_EQ(static_cast<int>(sim_core::SimulationStatus::ABORT_SATURATED), 2);
}

}  // namespace

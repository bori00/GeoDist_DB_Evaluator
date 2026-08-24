#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// Sample statistics shared by the simulators' result reporting.
//
// Scope note: this covers the *sorted-sample, linearly interpolated* percentile
// used by 2pl_simulator/SimulationResult.h and cockroach_simulation/SimulationResult.h.
//
// It deliberately does NOT cover the `get_percentile` lambdas in
// {DSQL,SSI,Sunstorm}LatencyCalculator.h. Those compute a quantile of a discrete
// probability distribution by walking a cumulative mass function -- a different
// algorithm over different inputs, not a duplicate of this one. Merging them
// would silently change the analytical latency numbers.
//
// Kept header-only/inline for the same floating-point reproducibility reason
// documented in TrendAnalysis.h.

namespace sim_core {

/**
 * @brief Linearly interpolated percentile of an already-sorted sample.
 *
 * @param sorted_values Ascending-sorted samples. Must not be empty.
 * @param pct Percentile in [0, 100].
 * @return Interpolated percentile value, or -1.0 if @p sorted_values is empty.
 */
inline double CalculatePercentileSorted(const std::vector<double>& sorted_values, double pct) {
    if (sorted_values.empty()) return -1.0;
    if (pct <= 0.0) return sorted_values.front();
    if (pct >= 100.0) return sorted_values.back();
    double rank = (pct / 100.0) * (sorted_values.size() - 1);
    size_t lower = static_cast<size_t>(std::floor(rank));
    size_t upper = static_cast<size_t>(std::ceil(rank));
    double weight = rank - lower;
    return sorted_values[lower] * (1.0 - weight) + sorted_values[upper] * weight;
}

/**
 * @brief The standard percentile set reported by the simulators.
 */
struct PercentileSet {
    double p25{-1.0};
    double p50{-1.0};
    double p75{-1.0};
    double p90{-1.0};
    double p99{-1.0};
    double p100{-1.0};
};

/**
 * @brief Sorts @p values in place and computes the standard percentile set.
 *
 * Returns an all -1.0 set for an empty input, matching the simulators'
 * "no data" sentinel.
 */
inline PercentileSet ComputePercentileSet(std::vector<double>& values) {
    PercentileSet out;
    if (values.empty()) return out;

    std::sort(values.begin(), values.end());
    out.p25 = CalculatePercentileSorted(values, 25.0);
    out.p50 = CalculatePercentileSorted(values, 50.0);
    out.p75 = CalculatePercentileSorted(values, 75.0);
    out.p90 = CalculatePercentileSorted(values, 90.0);
    out.p99 = CalculatePercentileSorted(values, 99.0);
    out.p100 = CalculatePercentileSorted(values, 100.0);
    return out;
}

}  // namespace sim_core

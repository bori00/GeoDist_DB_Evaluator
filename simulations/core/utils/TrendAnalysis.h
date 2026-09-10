#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include "simulations/core/utils/DataPoint.h"

// Shared trend-analysis primitives for the simulators' convergence checks.
//
// These functions were previously duplicated verbatim in five places
// (2pl_simulator/SimulationResult.h, cockroach_simulation/SimulationResult.h,
// dsql_simulator/DSQLSimulator.h, singleregion_ssi_simulator/SSISimulator.h and
// sunstorm_simulator/Simulator.h). The bodies below are byte-for-byte the
// former implementations -- do not "clean up" the arithmetic, since every
// published simulation result depends on reproducing it exactly.
//
// Header-only so sim_core stays an INTERFACE library with no compiled sources.

namespace sim_core {

/**
 * @brief Aggregates timestamped data points into fixed-size time buckets and computes the mean value per bucket.
 * @param data Vector of timestamped DataPoint elements.
 * @param bucket_size_ms Duration of each time bucket in milliseconds (default: 100.0 ms).
 * @return Vector of aggregated DataPoint elements representing bucket midpoints and mean values.
 */
inline std::vector<DataPoint> aggregate_into_time_buckets(const std::vector<DataPoint>& data, double bucket_size_ms = 100.0) {
    if (data.empty() || bucket_size_ms <= 0.0) {
        return {};
    }

    struct BucketStat {
        double sum_values{0.0};
        size_t count{0};
    };

    std::map<uint64_t, BucketStat> buckets;
    for (const auto& pt : data) {
        uint64_t b_idx = static_cast<uint64_t>(std::floor(pt.timestamp / bucket_size_ms));
        buckets[b_idx].sum_values += pt.value;
        buckets[b_idx].count++;
    }

    std::vector<DataPoint> aggregated;
    aggregated.reserve(buckets.size());
    for (const auto& [b_idx, stat] : buckets) {
        if (stat.count > 0) {
            double bucket_timestamp = (static_cast<double>(b_idx) + 0.5) * bucket_size_ms;
            double avg_value = stat.sum_values / static_cast<double>(stat.count);
            aggregated.push_back(DataPoint{bucket_timestamp, avg_value});
        }
    }

    return aggregated;
}

/**
 * @brief Buckets event timestamps into fixed-size windows and counts them.
 *
 * A counting sibling of aggregate_into_time_buckets, not a replacement: that one averages a value
 * per bucket and emits only buckets that received a sample, which is right for an abort-rate
 * series and wrong for a rate series. Here an empty bucket is the signal -- a stall shows up as a
 * run of zeros -- so every bucket in range is emitted, whether or not anything landed in it.
 *
 * Only buckets lying wholly inside [range_start_ms, range_end_ms) are produced. A clipped bucket
 * at either end would hold less than a bucket's worth of time and read as a dip, which would bias
 * a trend fit over the result.
 *
 * @param timestamps  Event times in ms, in any order.
 * @param range_start_ms Start of the range to bucket.
 * @param range_end_ms End of the range to bucket.
 * @param bucket_size_ms Bucket width in ms.
 * @return One DataPoint per whole bucket: bucket midpoint, and the number of events in it.
 */
inline std::vector<DataPoint> aggregate_counts_into_time_buckets(const std::vector<double>& timestamps,
                                                                double range_start_ms,
                                                                double range_end_ms,
                                                                double bucket_size_ms = 100.0) {
    std::vector<DataPoint> aggregated;
    if (bucket_size_ms <= 0.0 || range_end_ms <= range_start_ms) {
        return aggregated;
    }

    const int64_t first = static_cast<int64_t>(std::ceil(range_start_ms / bucket_size_ms));
    const int64_t last = static_cast<int64_t>(std::floor(range_end_ms / bucket_size_ms)) - 1;
    if (last < first) {
        return aggregated;
    }

    std::vector<double> counts(static_cast<size_t>(last - first + 1), 0.0);
    for (const double t : timestamps) {
        const int64_t b = static_cast<int64_t>(std::floor(t / bucket_size_ms));
        if (b >= first && b <= last) {
            counts[static_cast<size_t>(b - first)] += 1.0;
        }
    }

    aggregated.reserve(counts.size());
    for (size_t i = 0; i < counts.size(); ++i) {
        const double bucket_timestamp =
            (static_cast<double>(first + static_cast<int64_t>(i)) + 0.5) * bucket_size_ms;
        aggregated.push_back(DataPoint{bucket_timestamp, counts[i]});
    }
    return aggregated;
}

/**
 * @brief Evaluates whether a set of bucketed data points displays a statistically significant positive linear slope.
 *
 * Performs an ordinary least squares fit over the (timestamp, value) pairs and
 * runs a one-tailed t-test on the slope.
 *
 * @param data Vector of bucketed DataPoint elements.
 * @param alpha Significance level for the one-tailed hypothesis test (default: 0.05).
 *              NOTE: this parameter is currently unused -- the critical value is
 *              hardcoded to the alpha = 0.05 approximation below. Preserved as-is
 *              to keep the signature and behaviour identical to the original.
 * @return True if slope is positive and t-statistic exceeds critical value; false otherwise.
 */
inline bool is_significantly_increasing_time_aware(const std::vector<DataPoint>& data, double alpha = 0.05) {
    size_t n = data.size();
    if (n < 3) return false;

    // 1. Calculate means
    double sum_t = 0.0, sum_x = 0.0;
    for (const auto& pt : data) {
        sum_t += pt.timestamp;
        sum_x += pt.value;
    }
    double mean_t = sum_t / n;
    double mean_x = sum_x / n;

    // 2. Compute slope (beta1) and intercept (beta0)
    double num = 0.0, den = 0.0;
    for (const auto& pt : data) {
        num += (pt.timestamp - mean_t) * (pt.value - mean_x);
        den += (pt.timestamp - mean_t) * (pt.timestamp - mean_t);
    }

    if (den == 0.0) return false; // Avoid division by zero if all timestamps are identical

    double beta1 = num / den;

    // If slope is flat or negative, it's not increasing
    if (beta1 <= 0.0) return false;

    // 3. Compute Residual Standard Error
    double rss = 0.0; // Residual sum of squares
    for (const auto& pt : data) {
        double pred = mean_x + beta1 * (pt.timestamp - mean_t);
        double res = pt.value - pred;
        rss += res * res;
    }

    double df = static_cast<double>(n - 2); // Degrees of freedom
    if (df <= 0.0) return false;
    double residual_variance = rss / df;
    double se_beta1 = std::sqrt(residual_variance / den); // Standard Error of Slope

    if (se_beta1 == 0.0) return true; // Perfect line fit with positive slope

    // 4. Compute t-statistic
    double t_stat = beta1 / se_beta1;

    // Critical value approximation for one-tailed test at alpha = 0.05
    double t_critical = (df > 10.0 ? 1.73 : 2.0);

    return t_stat >= t_critical;
}

}  // namespace sim_core

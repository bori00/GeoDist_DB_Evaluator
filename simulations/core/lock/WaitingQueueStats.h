#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include "simulations/core/utils/Statistics.h"

namespace sim_core {

/// How often the simulators sample their lock waiting queues, when asked to.
inline constexpr double kWaitingQueueCheckIntervalMs = 100.0;

/// One sampling instant, summarised.
struct WaitingQueueSample {
    double time_ms{0.0};
    size_t total_locks{0};
    size_t locks_with_waiters{0};
    size_t total_waiting_txns{0};
    double avg{0.0};
    double p90{0.0};
    double p99{0.0};
    double p100{0.0};
};

/**
 * @brief The whole waiting-queue time series for one run.
 *
 * The division of labour is deliberate: the locking system reports a raw histogram and knows
 * nothing about statistics, the simulator only decides *when* to sample, and the summarising
 * lives here. That keeps the percentile convention in one place for both simulators, and means a
 * new metric is added without touching either of them.
 *
 * Samples arrive as a histogram rather than one entry per lock because a workload declares
 * millions of keys and contends on a handful: `histogram[i]` counts the locks with exactly `i`
 * waiters, so the common case is one big number at index 0 and a short tail.
 *
 * The statistics cover *every* lock, index 0 included. On an uncontended workload that means avg,
 * p90 and even p99 read 0 while p100 shows the deepest queue -- the percentiles only start to
 * separate once a real fraction of the database is contended. `locks_with_waiters` is carried
 * alongside precisely for that reason: it stays informative when the percentiles are all zero.
 */
class WaitingQueueStats {
public:
    /**
     * @brief Records one instant from a histogram of lock queue depths.
     *
     * @param time_ms Sampling instant.
     * @param depth_histogram `depth_histogram[i]` = number of locks holding exactly `i` waiters.
     *        Index 0 therefore carries the uncontended locks, and the total lock count is the sum.
     */
    void AddSample(double time_ms, const std::vector<size_t>& depth_histogram) {
        WaitingQueueSample sample;
        sample.time_ms = time_ms;

        size_t total_locks = 0;
        size_t total_waiting = 0;
        for (size_t depth = 0; depth < depth_histogram.size(); ++depth) {
            total_locks += depth_histogram[depth];
            if (depth > 0) {
                sample.locks_with_waiters += depth_histogram[depth];
                total_waiting += depth * depth_histogram[depth];
            }
        }
        sample.total_locks = total_locks;
        sample.total_waiting_txns = total_waiting;

        if (total_locks == 0) {
            // No locks to measure at all. Zeros rather than the -1.0 "no data" sentinel used for
            // latencies, so the plotted lines stay continuous.
            samples_.push_back(sample);
            return;
        }
        sample.avg = static_cast<double>(total_waiting) / static_cast<double>(total_locks);
        sample.p90 = PercentileOfHistogram(depth_histogram, total_locks, 90.0);
        sample.p99 = PercentileOfHistogram(depth_histogram, total_locks, 99.0);
        sample.p100 = PercentileOfHistogram(depth_histogram, total_locks, 100.0);
        samples_.push_back(sample);
    }

    /// A column-wise reduction over every sample of a run. Doubles throughout, because the mean of
    /// a count is not itself a count.
    struct Summary {
        double total_locks{0.0};
        double locks_with_waiters{0.0};
        double total_waiting_txns{0.0};
        double avg{0.0};
        double p90{0.0};
        double p99{0.0};
        double p100{0.0};
    };

    /// Column-wise mean over the whole run. All zeros when nothing was sampled.
    Summary Mean() const {
        Summary out;
        if (samples_.empty()) return out;
        for (const auto& s : samples_) {
            out.total_locks += static_cast<double>(s.total_locks);
            out.locks_with_waiters += static_cast<double>(s.locks_with_waiters);
            out.total_waiting_txns += static_cast<double>(s.total_waiting_txns);
            out.avg += s.avg;
            out.p90 += s.p90;
            out.p99 += s.p99;
            out.p100 += s.p100;
        }
        const double n = static_cast<double>(samples_.size());
        out.total_locks /= n;
        out.locks_with_waiters /= n;
        out.total_waiting_txns /= n;
        out.avg /= n;
        out.p90 /= n;
        out.p99 /= n;
        out.p100 /= n;
        return out;
    }

    /// Column-wise maximum over the whole run. Each column peaks independently -- the row is not
    /// any single sample, and its p100 is the deepest queue the run ever held.
    Summary Max() const {
        Summary out;
        if (samples_.empty()) return out;
        for (const auto& s : samples_) {
            out.total_locks = std::max(out.total_locks, static_cast<double>(s.total_locks));
            out.locks_with_waiters = std::max(out.locks_with_waiters, static_cast<double>(s.locks_with_waiters));
            out.total_waiting_txns = std::max(out.total_waiting_txns, static_cast<double>(s.total_waiting_txns));
            out.avg = std::max(out.avg, s.avg);
            out.p90 = std::max(out.p90, s.p90);
            out.p99 = std::max(out.p99, s.p99);
            out.p100 = std::max(out.p100, s.p100);
        }
        return out;
    }

    const std::vector<WaitingQueueSample>& samples() const { return samples_; }
    bool empty() const { return samples_.empty(); }
    size_t size() const { return samples_.size(); }

    static std::string CsvHeader() {
        return "workload,time_ms,total_locks,locks_with_waiters,total_waiting_txns,avg,p90,p99,p100";
    }

private:
    /**
     * @brief The same interpolated percentile the latencies use, read off a histogram.
     *
     * Expanding the histogram would mean materialising one entry per lock -- millions of them, a
     * hundred times a run -- so the sorted sample is walked implicitly instead. Identical results
     * to CalculatePercentileSorted on the expanded vector; a test pins the two together.
     */
    static double PercentileOfHistogram(const std::vector<size_t>& histogram, size_t count,
                                        double pct) {
        if (count == 0) return 0.0;
        const double rank = (pct <= 0.0)     ? 0.0
                          : (pct >= 100.0)   ? static_cast<double>(count - 1)
                                             : (pct / 100.0) * static_cast<double>(count - 1);
        const size_t lower = static_cast<size_t>(std::floor(rank));
        const size_t upper = static_cast<size_t>(std::ceil(rank));
        const double weight = rank - static_cast<double>(lower);

        const double lower_value = ValueAtSortedIndex(histogram, lower);
        if (upper == lower) return lower_value;
        return lower_value * (1.0 - weight) + ValueAtSortedIndex(histogram, upper) * weight;
    }

    /// Depth at position @p index of the ascending sequence the histogram stands for.
    static double ValueAtSortedIndex(const std::vector<size_t>& histogram, size_t index) {
        size_t seen = 0;
        for (size_t depth = 0; depth < histogram.size(); ++depth) {
            seen += histogram[depth];
            if (index < seen) return static_cast<double>(depth);
        }
        return histogram.empty() ? 0.0 : static_cast<double>(histogram.size() - 1);
    }

    std::vector<WaitingQueueSample> samples_;
};

}  // namespace sim_core

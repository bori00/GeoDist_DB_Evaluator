#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/TrendAnalysis.h"

// Shared core for the attempt-record simulators (DSQL, SSI, Sunstorm).
//
// These three record per-attempt outcomes and derive convergence from them,
// using identical logic. What differs is the protocol: the event enum and loop,
// the concurrency controller, the latency calculator and the CSV column sets --
// all of which stay in the derived classes.
//
// CRTP rather than virtuals: GetTimespanEnd() needs the protocol's
// derived().GetUnfinishedAttempt1TimespanEnd(), whose implementation differs (DSQL tracks
// transaction pointers, SSI and Sunstorm a deque of ids).

namespace sim_core {

/// One recorded transaction attempt.
struct AttemptRecord {
    double start_time{0.0};
    double decision_time{0.0};
    size_t category_index{0};
    int attempt_count{1};
    bool is_aborted{false};
};

/// Abort rate for one (category, attempt number) pair.
struct AttemptStat {
    size_t category_index{0};
    int attempt_count{1};
    uint64_t total_attempts{0};
    uint64_t aborted_attempts{0};
    double abort_rate{0.0};
};

template <typename Derived, typename WorkloadT>
class FamilyBSimulatorBase {
public:
    // Identical in all three simulators. kMaxSimulationTimeMs is NOT here: it is
    // 80000 for SSI and 50000 for DSQL/Sunstorm, and only feeds the derived
    // class's max_simulation_time_ms.
    static constexpr double kBucketSizeMs = 100.0;
    static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
    static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;
    static constexpr double kStabilityWindowMs = 5000.0;
    static constexpr double kStabilityCheckIntervalMs = 1000.0;
    static constexpr size_t kMinTxnsPerCategoryInStabilityWindow = 5;
    static constexpr size_t kMinTxnsPerCategoryInSaturationWindow = 25;
    /// 1st-attempt abort rate above which a category counts as saturated.
    /// Family A uses its own value (2PL 0.99, Cockroach 0.975).
    static constexpr double kAbortRateSaturationThreshold = 0.99;
    /// Throughput criterion, same values as Family A's ConvergenceConfig: the fraction of the
    /// requested transactions that must have committed over the throughput window, and the
    /// requested transactions that window must span.
    static constexpr double kMinThroughputRatio = 0.99;
    static constexpr size_t kMinTxnsThroughput = 100;

    explicit FamilyBSimulatorBase(const WorkloadT& wl) : workload(wl) {}

    const WorkloadT& workload;

    SimulationStatus GetStatus() const { return status_; }
    double GetCurrentTime() const { return current_time_; }

    double GetTimespanStart() const {
        if (status_ == SimulationStatus::CONVERGED && converged_t_start_ > 0.0) {
            return converged_t_start_;
        }
        if (status_ == SimulationStatus::ABORT_SATURATED && saturated_t_start_ > 0.0) {
            return saturated_t_start_;
        }
        return 1000.0;
    }

    double GetTimespanEnd() const {
        if (status_ == SimulationStatus::CONVERGED && converged_t_end_ > 0.0) {
            return converged_t_end_;
        }
        if (status_ == SimulationStatus::ABORT_SATURATED && saturated_t_end_ > 0.0) {
            return saturated_t_end_;
        }
        return derived().GetUnfinishedAttempt1TimespanEnd();
    }

    std::vector<AttemptStat> ComputeAttemptAbortRates() const {
        double t_start = GetTimespanStart();
        double t_end = GetTimespanEnd();

        std::map<std::pair<size_t, int>, std::pair<uint64_t, uint64_t>> stats;

        for (const auto& rec : attempt_records_) {
            if (rec.start_time >= t_start && rec.start_time <= t_end) {
                auto key = std::make_pair(rec.category_index, rec.attempt_count);
                stats[key].first += 1;
                if (rec.is_aborted) {
                    stats[key].second += 1;
                }
            }
        }

        std::vector<AttemptStat> result;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            int max_attempt = 1;
            for (const auto& [key, val] : stats) {
                if (key.first == c && key.second > max_attempt) {
                    max_attempt = key.second;
                }
            }

            for (int a = 1; a <= max_attempt; ++a) {
                auto key = std::make_pair(c, a);
                uint64_t total = 0;
                uint64_t aborted = 0;
                auto it = stats.find(key);
                if (it != stats.end()) {
                    total = it->second.first;
                    aborted = it->second.second;
                }
                double rate = (total > 0) ? (static_cast<double>(aborted) / static_cast<double>(total)) : 0.0;
                result.push_back(AttemptStat{c, a, total, aborted, rate});
            }
        }

        return result;
    }

    bool CheckAbortRateSaturation() const {
        double window_end = derived().GetUnfinishedAttempt1TimespanEnd();
        if (window_end < kAbortRateSaturationIntervalMs) {
            return false;
        }

        double default_window_start = window_end - kAbortRateSaturationIntervalMs;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> all_cat_attempt1;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1 && rec.start_time <= window_end) {
                    all_cat_attempt1.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            if (all_cat_attempt1.size() < kMinTxnsPerCategoryInSaturationWindow) {
                continue;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (const auto& pt : all_cat_attempt1) {
                if (pt.timestamp >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < kMinTxnsPerCategoryInSaturationWindow) {
                size_t target_idx = all_cat_attempt1.size() - kMinTxnsPerCategoryInSaturationWindow;
                cat_window_start = all_cat_attempt1[target_idx].timestamp;
            }

            uint64_t total = 0;
            uint64_t aborted = 0;
            for (const auto& pt : all_cat_attempt1) {
                if (pt.timestamp >= cat_window_start) {
                    total++;
                    if (pt.value == 1.0) {
                        aborted++;
                    }
                }
            }

            if (total >= kMinTxnsPerCategoryInSaturationWindow) {
                double rate = static_cast<double>(aborted) / static_cast<double>(total);
                if (rate > kAbortRateSaturationThreshold) {
                    saturated_t_start_ = cat_window_start;
                    saturated_t_end_ = window_end;
                    return true;
                }
            }
        }
        return false;
    }

    /**
     * @brief Checks whether the committed throughput over the window ending at the current time
     *        reaches the requested rate.
     *
     * Counts commits by decision_time rather than arrivals by start_time. Arrivals are an open
     * loop -- the next one is scheduled unconditionally -- so a start-indexed count over any
     * interval is the requested rate by construction and can never fail. Commits can.
     *
     * Anchored at the current time, not at GetUnfinishedAttempt1TimespanEnd(): the abort and
     * stability checks both end there, and that bound is drained by definition, so neither can
     * see a retry backlog still building after it.
     *
     * The window is widened until it spans kMinTxnsThroughput requested transactions, so the 1%
     * tolerance is never decided by one or two transactions landing either side of an edge. That
     * always fits: max_simulation_time_ms is max(1000/tps seconds, 50s), i.e. room for 1000.
     */
    bool CheckThroughputMet() const {
        double tps = workload.kTxnPerSecond;
        if (tps <= 0.0) return true;

        double window = std::max(kStabilityWindowMs,
                                 (static_cast<double>(kMinTxnsThroughput) / tps) * 1000.0);
        double window_start = current_time_ - window;
        // Measurement starts at 1000ms; a window reaching past that has no history to judge.
        if (window_start < 1000.0) return false;

        size_t committed = 0;
        for (const auto& rec : attempt_records_) {
            if (!rec.is_aborted && rec.decision_time >= window_start && rec.decision_time <= current_time_) {
                committed++;
            }
        }

        double expected = tps * window / 1000.0;
        return static_cast<double>(committed) >= kMinThroughputRatio * expected;
    }

    bool CheckConvergence(double& out_converged_t_start, double& out_converged_t_end) const {
        double t_end_candidate = derived().GetUnfinishedAttempt1TimespanEnd();
        if (t_end_candidate < 1000.0 + kStabilityWindowMs) {
            return false;
        }

        // Delivered throughput at the present instant, not over the drained window: the abort
        // trend below cannot see a retry backlog building after t_end_candidate.
        if (!CheckThroughputMet()) {
            return false;
        }

        double default_window_start = t_end_candidate - kStabilityWindowMs;
        double min_cat_window_start = default_window_start;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> all_cat_attempt1_datapoints;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1 && rec.start_time <= t_end_candidate) {
                    all_cat_attempt1_datapoints.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            if (all_cat_attempt1_datapoints.size() < kMinTxnsPerCategoryInStabilityWindow) {
                return false;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (const auto& pt : all_cat_attempt1_datapoints) {
                if (pt.timestamp >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < kMinTxnsPerCategoryInStabilityWindow) {
                size_t target_idx = all_cat_attempt1_datapoints.size() - kMinTxnsPerCategoryInStabilityWindow;
                cat_window_start = all_cat_attempt1_datapoints[target_idx].timestamp;
            }

            if (cat_window_start < min_cat_window_start) {
                min_cat_window_start = cat_window_start;
            }

            std::vector<DataPoint> cat_datapoints;
            for (const auto& pt : all_cat_attempt1_datapoints) {
                if (pt.timestamp >= cat_window_start) {
                    cat_datapoints.push_back(pt);
                }
            }

            auto bucketed = aggregate_into_time_buckets(cat_datapoints, kBucketSizeMs);
            if (is_significantly_increasing_time_aware(bucketed)) {
                return false;
            }
        }

        out_converged_t_start = min_cat_window_start;
        out_converged_t_end = t_end_candidate;
        return true;
    }

    bool ExportCsvForPlotting(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open plot CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";

        double t_start = GetTimespanStart();
        double t_end = GetTimespanEnd();
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> cat_datapoints;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1) {
                    cat_datapoints.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            auto bucketed = aggregate_into_time_buckets(cat_datapoints, kBucketSizeMs);
            for (const auto& pt : bucketed) {
                file << c << ","
                     << pt.timestamp << ","
                     << 0.0 << ","
                     << pt.value << ","
                     << t_start << ","
                     << t_end << "\n";
            }
        }

        file.close();
        return true;
    }

protected:
    const Derived& derived() const { return *static_cast<const Derived*>(this); }

    SimulationStatus status_{SimulationStatus::NOT_CONVERGED};
    double current_time_{0.0};
    double converged_t_start_{0.0};
    double converged_t_end_{0.0};
    mutable double saturated_t_start_{0.0};
    mutable double saturated_t_end_{0.0};
    std::vector<AttemptRecord> attempt_records_;
};

}  // namespace sim_core

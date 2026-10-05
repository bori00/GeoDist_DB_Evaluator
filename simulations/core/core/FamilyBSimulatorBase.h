#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/TrendAnalysis.h"

// Shared core for the attempt-record simulators (SSI, Sunstorm).
//
// These record per-attempt outcomes and derive convergence from them,
// using identical logic. What differs is the protocol: the event enum and loop,
// the concurrency controller, the latency calculator and the CSV column sets --
// all of which stay in the derived classes.
//
// CRTP rather than virtuals: GetTimespanEnd() needs the protocol's
// derived().GetUnfinishedAttempt1TimespanEnd(), whose implementation is the protocol's.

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
    // Identical in both simulators. kMaxSimulationTimeMs is NOT here: it is
    // 80000 for SSI and 50000 for Sunstorm, the floor of MaxSimulationTimeMs.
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
    ///
    /// 10% of slack, not 1%, for two reasons. The verdict is judged repeatedly -- once per
    /// stability check -- and the committed count over a window oscillates around the offered
    /// rate even when the database is keeping up, so a tight bound ends runs that were meeting
    /// their target. And the bound has to clear the measurement noise: at a low request rate a
    /// window spans few enough transactions that a 1-2.5% shortfall is a couple of transactions
    /// landing either side of the window edge, which is not evidence of anything.
    static constexpr double kMinThroughputRatio = 0.90;
    static constexpr size_t kMinTxnsThroughput = 100;
    /// The floor for declaring the offered load unservable, and the window it is measured
    /// over. Deliberately the same ratio convergence demands: the two criteria are then exact
    /// complements, so a run whose delivered rate has settled either meets the bar and can
    /// converge, or misses it and is unservable. Any lower value would leave a band in
    /// between where a workload neither converges nor stops, which is the case this state
    /// exists to end.
    static constexpr double kThroughputUnfulfilledRatio = kMinThroughputRatio;
    /// Wider than the stability window: the committed count over a window oscillates around the
    /// offered rate, its noise falls as 1/sqrt(window), and this verdict is terminal and taken
    /// repeatedly. A wider window buys a steadier level at the cost of a later verdict.
    static constexpr double kThroughputUnfulfilledWindowMs = 10000.0;
    /// Commits a trend bucket should expect before its slope fit means anything. At 100ms and a
    /// low request rate a bucket holds 0 or 1 commits; the fit is then pure noise, never finds a
    /// rise, and so waves every verdict through instead of guarding it. Widening the bucket
    /// trades resolution for samples, which is the right way round for a stopping decision.
    static constexpr double kMinCommitsPerTrendBucket = 10.0;
    /// Buckets the trend fit needs to be worth running. Below this the window cannot be judged.
    static constexpr size_t kMinTrendBuckets = 10;

    explicit FamilyBSimulatorBase(const WorkloadT& wl) : workload(wl) {}

    /// The run's time limit: at least @p floor_ms, room for 1000 requested transactions, and room
    /// for the rarest category to reach kMinTxnsPerCategoryInStabilityWindow three times over --
    /// the same margin 2PL uses. Without the last term a rare category (e.g. a multi-region RO
    /// twin at 1 tps) cannot converge before the run is cut off.
    static double MaxSimulationTimeMs(const WorkloadT& wl, double floor_ms) {
        double tps = wl.kTxnPerSecond;
        if (tps <= 0.0) return floor_ms;
        double limit = std::max((1000.0 / tps) * 1000.0, floor_ms);
        double min_weight = 1.0;
        for (const auto& [category, weight] : wl.categories) {
            if (weight > 0.0 && weight < min_weight) min_weight = weight;
        }
        double rarest_ms = (kMinTxnsPerCategoryInStabilityWindow * 3.0) / (min_weight * tps) * 1000.0;
        return std::max(limit, rarest_ms);
    }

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
        // Guarded on the end, not the start: a window opening at 0.0 is legitimate.
        if (status_ == SimulationStatus::THROUGHPUT_UNFULFILLED && throughput_unfulfilled_t_end_ > 0.0) {
            return throughput_unfulfilled_t_start_;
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
        if (status_ == SimulationStatus::THROUGHPUT_UNFULFILLED && throughput_unfulfilled_t_end_ > 0.0) {
            return throughput_unfulfilled_t_end_;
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

    /// First-attempt abort rate per category, measured over the reported window.
    /// Zero for a category with no first attempts in it.
    std::vector<double> FirstAttemptAbortRates() const {
        std::vector<double> rates(workload.categories.size(), 0.0);
        for (const auto& stat : ComputeAttemptAbortRates()) {
            if (stat.attempt_count == 1 && stat.category_index < rates.size()) {
                rates[stat.category_index] = stat.abort_rate;
            }
        }
        return rates;
    }

    /// Whether the run ended in a state that has no finite latency to report.
    ///
    /// Both terminal failures leave the queue growing: under ABORT_SATURATED transactions
    /// retry without ever committing, under THROUGHPUT_UNFULFILLED arrivals outrun commits
    /// for good. The retry model answers either with SaturatedResult, which ignores the
    /// abort rates handed to it -- so rates stay as measured and this flag alone decides
    /// the latencies. Kept here rather than in each simulator so the three cannot drift.
    bool LatencyIsUnbounded() const {
        return status_ == SimulationStatus::ABORT_SATURATED ||
               status_ == SimulationStatus::THROUGHPUT_UNFULFILLED;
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
     * always fits: MaxSimulationTimeMs leaves room for at least 1000.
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

    /**
     * @brief Detects a workload the database cannot keep up with.
     *
     * Fires when commits over the trailing kThroughputUnfulfilledWindowMs fall below
     * kThroughputUnfulfilledRatio of the requested rate, once that same window's worth of
     * transactions has committed in total. The total gate keeps ramp-up out of it: before the
     * run has delivered one window of transactions there is no shortfall to measure, only a
     * system that has not started yet.
     *
     * The level test is the exact complement of CheckThroughputMet, which asks the same
     * question of the same window for convergence. What separates them is the trend: falling
     * short while the rate is still climbing only means the retry pipeline has yet to fill, so
     * the run continues. Falling short once the rate has levelled off means it is not going to
     * be reached, so the run stops rather than carrying on to the cutoff -- which is what made
     * these workloads take hours to produce a NOT_CONVERGED they were never going to escape.
     */
    bool CheckThroughputUnfulfilled(double& out_t_start, double& out_t_end) const {
        const double tps = workload.kTxnPerSecond;
        if (tps <= 0.0) return false;

        // Widened exactly as CheckThroughputMet widens it, so the two judge the same window and
        // stay complements at every rate. At 10tps a fixed 5s window spans 50 transactions, where
        // a 1% shortfall is a single transaction.
        const double window = std::max(kThroughputUnfulfilledWindowMs,
                                       (static_cast<double>(kMinTxnsThroughput) / tps) * 1000.0);
        const double window_start = current_time_ - window;
        // Measurement starts at 1000ms; a window reaching past that would fold ramp-up into the
        // measured rate and read as a shortfall.
        if (window_start < 1000.0) {
            // TEMPORARY DIAGNOSTIC -- strip before committing.
            std::cerr << "[TU] t=" << current_time_ << "ms  window=" << window << "ms\n"
                      << "     gate0 history : only " << (current_time_ - 1000.0)
                      << "ms of measurable history, need " << window
                      << "ms -> STOP (no verdict possible before t="
                      << (1000.0 + window) << "ms)\n"
                      << "     verdict       : keep running" << std::endl;
            return false;
        }

        std::vector<double> commit_times_in_window;
        size_t committed_total = 0;
        for (const auto& rec : attempt_records_) {
            if (rec.is_aborted) continue;
            committed_total++;
            if (rec.decision_time >= window_start && rec.decision_time <= current_time_) {
                commit_times_in_window.push_back(rec.decision_time);
            }
        }

        // Gate 1: nothing to conclude until the run has delivered a window's worth of
        // transactions in total. Before that the shortfall is just a system that has not
        // started yet.
        const double window_txns = tps * window / 1000.0;

        // Gate 1: nothing to conclude until the run has delivered a window's worth of
        // transactions in total. Before that the shortfall is just a system that has not
        // started yet.
        const bool g1_pass = static_cast<double>(committed_total) >= window_txns;

        // Gate 2: the rate over the window is short of the requested one.
        const bool g2_pass =
            static_cast<double>(commit_times_in_window.size()) < kThroughputUnfulfilledRatio * window_txns;

        // Gate 3: and it has stopped climbing. Committed throughput rises while the retry
        // pipeline fills, so a shortfall on its own does not mean the rate is unreachable --
        // only that it has not been reached yet. It plateaus either way, at the offered rate
        // if the database can serve it and at the database's capacity if it cannot, so the
        // plateau is what makes the level meaningful. Same test the abort-rate trend uses,
        // over commits per bucket rather than abort outcomes.
        const double trend_bucket_ms =
            std::max(kBucketSizeMs, kMinCommitsPerTrendBucket * 1000.0 / tps);
        const auto buckets = aggregate_counts_into_time_buckets(
            commit_times_in_window, window_start, current_time_, trend_bucket_ms);
        const bool enough_buckets = buckets.size() >= kMinTrendBuckets;
        const bool rising = enough_buckets && is_significantly_increasing_time_aware(buckets);
        const bool g3_pass = enough_buckets && !rising;

        DbgThroughput(committed_total, window_txns, commit_times_in_window.size(), window,
                      buckets, trend_bucket_ms, enough_buckets, rising, g1_pass, g2_pass, g3_pass);

        if (!g1_pass || !g2_pass || !g3_pass) {
            return false;
        }

        out_t_start = window_start;
        out_t_end = current_time_;
        return true;
    }

    // TEMPORARY DIAGNOSTIC -- strip before committing.
    void DbgThroughput(size_t committed_total, double window_txns, size_t in_window, double window,
                       const std::vector<DataPoint>& buckets, double trend_bucket_ms,
                       bool enough_buckets, bool rising,
                       bool g1_pass, bool g2_pass, bool g3_pass) const {
        double slope = 0.0;
        if (buckets.size() >= 3) {
            double st = 0.0, sx = 0.0;
            for (const auto& p : buckets) { st += p.timestamp; sx += p.value; }
            const double mt = st / buckets.size(), mx = sx / buckets.size();
            double num = 0.0, den = 0.0;
            for (const auto& p : buckets) {
                num += (p.timestamp - mt) * (p.value - mx);
                den += (p.timestamp - mt) * (p.timestamp - mt);
            }
            if (den != 0.0) slope = num / den;
        }
        const double pct = (window_txns > 0.0) ? 100.0 * static_cast<double>(in_window) / window_txns : 0.0;
        const double still_needed = window_txns - static_cast<double>(committed_total);

        std::cerr << "[TU] t=" << current_time_ << "ms  window=" << window << "ms\n"
                  << "     gate1 warm-up : " << committed_total << " committed so far, need "
                  << window_txns << " -> "
                  << (g1_pass ? "PASS (enough has committed to judge the rate)"
                              : "STOP (still ramping up; "
                                + std::to_string(static_cast<long long>(still_needed))
                                + " more commits needed before this check can fire)")
                  << "\n"
                  << "     gate2 level   : " << in_window << " commits in window = " << pct
                  << "% of requested, floor is " << (100.0 * kThroughputUnfulfilledRatio) << "% -> "
                  << (g2_pass ? "PASS (delivered rate is short of the requested one)"
                              : "STOP (database is keeping up with the requested rate)")
                  << "\n"
                  << "     gate3 plateau : " << buckets.size() << " buckets of " << trend_bucket_ms
                  << "ms, slope=" << slope << " -> "
                  << (!enough_buckets
                          ? "STOP (too few buckets to fit a trend; refusing to judge)"
                          : (rising ? "STOP (rate still rising; retry pipeline may still be filling)"
                                    : "PASS (rate has stopped rising, so the level is meaningful)"))
                  << "\n"
                  << "     verdict       : "
                  << ((g1_pass && g2_pass && g3_pass) ? "THROUGHPUT_UNFULFILLED -- stopping"
                                                      : "keep running")
                  << std::endl;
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

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms,"
                "throughput_txn_per_sec,expected_throughput_txn_per_sec,throughput_shortfall_pct,status\n";

        const std::string status_str = SimulationStatusToString(status_);

        const double t_start = GetTimespanStart();
        const double t_end = GetTimespanEnd();
        const size_t num_categories = workload.categories.size();
        const double bucket_seconds = kBucketSizeMs / 1000.0;

        double total_weight = 0.0;
        for (const auto& cat : workload.categories) {
            total_weight += cat.second;
        }

        // Committed transactions per bucket, summed over categories, for the "total" series.
        std::map<uint64_t, double> total_commits;

        for (size_t c = 0; c < num_categories; ++c) {
            // Abort rate is a per-first-attempt average; throughput is a count of commits,
            // indexed by when they committed rather than when they started. A transaction
            // that starts in one bucket and commits in another belongs to the later one --
            // indexing by start time would report the completion rate of an arrival cohort,
            // not the rate the database delivered.
            std::vector<DataPoint> abort_points;
            std::vector<double> commit_times;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index != c) continue;
                if (rec.attempt_count == 1) {
                    abort_points.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
                if (!rec.is_aborted) {
                    commit_times.push_back(rec.decision_time);
                }
            }

            std::map<uint64_t, double> abort_by_bucket;
            for (const auto& pt : aggregate_into_time_buckets(abort_points, kBucketSizeMs)) {
                abort_by_bucket[static_cast<uint64_t>(pt.timestamp / kBucketSizeMs)] = pt.value;
            }

            // Counting aggregation, so a bucket in which nothing committed is emitted as zero
            // rather than dropped -- a stall has to be visible as a dip, not a gap.
            std::map<uint64_t, double> commits_by_bucket;
            for (const auto& pt : aggregate_counts_into_time_buckets(commit_times, 0.0, current_time_, kBucketSizeMs)) {
                commits_by_bucket[static_cast<uint64_t>(pt.timestamp / kBucketSizeMs)] = pt.value;
                total_commits[static_cast<uint64_t>(pt.timestamp / kBucketSizeMs)] += pt.value;
            }

            const double expected_c = (total_weight > 0.0)
                ? workload.kTxnPerSecond * workload.categories[c].second / total_weight
                : 0.0;

            std::set<uint64_t> all_buckets;
            for (const auto& [b, _] : abort_by_bucket) all_buckets.insert(b);
            for (const auto& [b, _] : commits_by_bucket) all_buckets.insert(b);

            for (const uint64_t b : all_buckets) {
                const double bucket_ts = (static_cast<double>(b) + 0.5) * kBucketSizeMs;
                const bool has_commits = commits_by_bucket.count(b) > 0;
                const double tp = has_commits ? commits_by_bucket[b] / bucket_seconds : 0.0;

                file << c << "," << bucket_ts << "," << 0.0 << ",";
                // Left empty where the bucket held no first attempt: the abort series has no
                // value there, and a zero would read as "nothing aborted".
                if (abort_by_bucket.count(b) > 0) file << abort_by_bucket[b];
                file << "," << t_start << "," << t_end << ","
                     << tp << "," << expected_c << ",";
                if (expected_c > 0.0) file << 100.0 * (expected_c - tp) / expected_c;
                file << "," << status_str << "\n";
            }
        }

        const double expected_total = workload.kTxnPerSecond;
        for (const auto& [b, commits] : total_commits) {
            const double bucket_ts = (static_cast<double>(b) + 0.5) * kBucketSizeMs;
            const double tp = commits / bucket_seconds;
            file << "total," << bucket_ts << ",0,," << t_start << "," << t_end << ","
                 << tp << "," << expected_total << ",";
            if (expected_total > 0.0) file << 100.0 * (expected_total - tp) / expected_total;
            file << "," << status_str << "\n";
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
    double throughput_unfulfilled_t_start_{0.0};
    double throughput_unfulfilled_t_end_{0.0};
    std::vector<AttemptRecord> attempt_records_;
};

}  // namespace sim_core

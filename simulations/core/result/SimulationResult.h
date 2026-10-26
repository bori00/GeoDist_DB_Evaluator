#pragma once

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/Statistics.h"
#include "simulations/core/utils/TrendAnalysis.h"

#include <memory>

// Shared result model for the transaction-list simulators (2PL, Cockroach, DSQL).
// Templated on the protocol's TxnCategory -- the only type they do not share.

#include "simulations/core/lock/WaitingQueueStats.h"

namespace sim_core {

/// Bucket size in milliseconds for timeline plotting exports.
constexpr double kPlotBucketSizeMs = 100.0;

template <typename TxnCategoryT>
class CategoryAnalysisResult {
public:
    struct AttemptStats {
        size_t total_attempts{0};
        size_t aborted_attempts{0};

        double GetAbortRate() const {
            if (total_attempts == 0) return 0.0;
            return static_cast<double>(aborted_attempts) / static_cast<double>(total_attempts);
        }
    };

    CategoryAnalysisResult() = default;
    CategoryAnalysisResult(size_t index, TxnCategoryT cat, double weight)
        : category_index_(index), category_(std::move(cat)), weight_(weight) {}

    // Property getters
    size_t GetCategoryIndex() const { return category_index_; }
    const TxnCategoryT& GetCategory() const { return category_; }
    double GetWeight() const { return weight_; }

    size_t GetSteadyStateTotalCount() const { return steady_state_total_count_; }
    size_t GetSteadyStateCompletedCount() const { return steady_state_completed_count_; }
    size_t GetSteadyStateInFlightCount() const { return steady_state_in_flight_count_; }

    const std::map<int, AttemptStats>& GetSteadyStateAttemptStats() const { return steady_state_attempt_stats_; }

    const std::vector<DataPoint>& GetSteadyStateCompletedDatapoints() const { return steady_state_completed_datapoints_; }
    const std::vector<DataPoint>& GetSteadyStateAttempt1AbortDatapoints() const { return steady_state_attempt_1_txn_abort_datapoints_; }

    const std::vector<DataPoint>& GetAllCompletedDatapoints() const { return all_completed_datapoints_; }
    const std::vector<DataPoint>& GetAllAttempt1AbortDatapoints() const { return all_attempt_1_txn_abort_datapoints_; }

    bool IsLatencyIncreasingTrend() const { return is_latency_increasing_trend_; }
    bool IsAbortRateIncreasingTrend() const { return is_abort_rate_increasing_trend_; }

    // Recording methods
    void RecordCompleted(double start_ts, double latency, int attempt_count, bool is_steady_state) {
        all_completed_datapoints_.push_back(DataPoint{start_ts, latency});
        all_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, attempt_count > 1 ? 1.0 : 0.0});

        if (is_steady_state) {
            steady_state_total_count_++;
            steady_state_completed_count_++;
            steady_state_completed_datapoints_.push_back(DataPoint{start_ts, latency});

            record_prior_aborted_attempts(attempt_count);
            steady_state_attempt_stats_[attempt_count].total_attempts++;

            steady_state_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, attempt_count > 1 ? 1.0 : 0.0});
        }
    }

    void RecordAborted(double start_ts, int attempt_count, bool is_steady_state) {
        all_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, 1.0});

        if (is_steady_state) {
            steady_state_total_count_++;

            record_prior_aborted_attempts(attempt_count);
            steady_state_attempt_stats_[attempt_count].total_attempts++;
            steady_state_attempt_stats_[attempt_count].aborted_attempts++;

            steady_state_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, 1.0});
        }
    }

    void RecordInFlight(double start_ts, int attempt_count, bool is_steady_state) {
        if (attempt_count > 1) {
            all_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, 1.0});
        }

        if (is_steady_state) {
            steady_state_total_count_++;
            steady_state_in_flight_count_++;

            record_prior_aborted_attempts(attempt_count);
            if (attempt_count > 1) {
                steady_state_attempt_1_txn_abort_datapoints_.push_back(DataPoint{start_ts, 1.0});
            }
        }
    }

    // Performance & trend calculation methods
    double GetAverageLatencyMs() const {
        if (avg_latency_ != -1.0) return avg_latency_;

        if (steady_state_completed_datapoints_.empty()) {
            avg_latency_ = 0.0;
            return avg_latency_;
        }

        double sum = 0.0;
        for (const auto& pt : steady_state_completed_datapoints_) {
            sum += pt.value;
        }
        avg_latency_ = sum / static_cast<double>(steady_state_completed_datapoints_.size());
        return avg_latency_;
    }

    void ComputePercentiles() const {
        if (p25_ != -1.0) return; // Cached

        if (steady_state_completed_datapoints_.empty()) {
            p25_ = p50_ = p75_ = p90_ = p99_ = p100_ = -1.0;
            return;
        }

        std::vector<double> latencies;
        latencies.reserve(steady_state_completed_datapoints_.size());
        for (const auto& pt : steady_state_completed_datapoints_) {
            latencies.push_back(pt.value);
        }

        // Sorting and interpolation now live in sim_core/utils/Statistics.h.
        const sim_core::PercentileSet pcts = sim_core::ComputePercentileSet(latencies);
        p25_ = pcts.p25;
        p50_ = pcts.p50;
        p75_ = pcts.p75;
        p90_ = pcts.p90;
        p99_ = pcts.p99;
        p100_ = pcts.p100;
    }

    double GetP25() const { ComputePercentiles(); return p25_; }
    double GetP50() const { ComputePercentiles(); return p50_; }
    double GetP75() const { ComputePercentiles(); return p75_; }
    double GetP90() const { ComputePercentiles(); return p90_; }
    double GetP99() const { ComputePercentiles(); return p99_; }
    double GetP100() const { ComputePercentiles(); return p100_; }

    /**
     * @brief Computes latency and 1st-attempt abort rate trends on recorded steady-state data points.
     */
    void AnalyzeTrends() {
        auto bucketed_latency = aggregate_into_time_buckets(steady_state_completed_datapoints_, 100.0);
        is_latency_increasing_trend_ = is_significantly_increasing_time_aware(bucketed_latency);

        auto bucketed_abort = aggregate_into_time_buckets(steady_state_attempt_1_txn_abort_datapoints_, 100.0);
        is_abort_rate_increasing_trend_ = is_significantly_increasing_time_aware(bucketed_abort);
    }

private:
    void record_prior_aborted_attempts(int attempt_count) {
        for (int a = 1; a < attempt_count; ++a) {
            steady_state_attempt_stats_[a].total_attempts++;
            steady_state_attempt_stats_[a].aborted_attempts++;
        }
    }

    size_t category_index_{0};
    TxnCategoryT category_;
    double weight_{0.0};

    size_t steady_state_total_count_{0};
    size_t steady_state_completed_count_{0};
    size_t steady_state_in_flight_count_{0};

    std::map<int, AttemptStats> steady_state_attempt_stats_;

    std::vector<DataPoint> steady_state_completed_datapoints_;
    std::vector<DataPoint> steady_state_attempt_1_txn_abort_datapoints_;

    std::vector<DataPoint> all_completed_datapoints_;
    std::vector<DataPoint> all_attempt_1_txn_abort_datapoints_;

    bool is_latency_increasing_trend_{false};
    bool is_abort_rate_increasing_trend_{false};

    mutable double avg_latency_{-1.0};
    mutable double p25_{-1.0};
    mutable double p50_{-1.0};
    mutable double p75_{-1.0};
    mutable double p90_{-1.0};
    mutable double p99_{-1.0};
    mutable double p100_{-1.0};
};

template <typename TxnCategoryT>
class SimulationResult {
public:
    SimulationResult() = default;

    SimulationResult(double total_sim_time_ms,
                     size_t total_gen_txns,
                     bool restart_aborted,
                     double t_start_ms,
                     double t_end_ms,
                     double arrival_rate_txns_per_sec,
                     const std::vector<std::pair<TxnCategoryT, double>>& categories,
                     bool abort_rate_is_saturated = false,
                     bool is_converged = false,
                     bool throughput_unfulfilled = false,
                     double t_completed_up_to_ms = 0.0,
                     double t_resolved_up_to_ms = 0.0,
                     size_t total_aborts_count = 0,
                     size_t deadlock_aborts_count = 0,
                     const std::vector<size_t>& output_category_indices = {})
        : total_simulation_time_ms_(total_sim_time_ms),
          total_generated_txns_(total_gen_txns),
          restart_aborted_txns_(restart_aborted),
          t_start_(t_start_ms),
          t_end_(t_end_ms),
          arrival_rate_txns_per_sec_(arrival_rate_txns_per_sec),
          abort_rate_is_saturated_(abort_rate_is_saturated),
          is_converged_(is_converged),
          throughput_unfulfilled_(throughput_unfulfilled),
          t_completed_up_to_(t_completed_up_to_ms),
          t_resolved_up_to_(t_resolved_up_to_ms),
          total_aborts_count_(total_aborts_count),
          deadlock_aborts_count_(deadlock_aborts_count) {
        // Categories are looked up by position; @p output_category_indices, when given, is the
        // txn_index each one is reported under (its position in the workload file).
        category_results_.reserve(categories.size());
        for (size_t i = 0; i < categories.size(); ++i) {
            const size_t output_index = output_category_indices.empty() ? i : output_category_indices.at(i);
            category_results_.emplace_back(output_index, categories[i].first, categories[i].second);
        }
    }

    // Property getters
    double GetTotalSimulationTimeMs() const { return total_simulation_time_ms_; }
    size_t GetTotalGeneratedTxns() const { return total_generated_txns_; }
    size_t GetTotalCompletedTxns() const { return total_completed_txns_; }
    size_t GetTotalAbortedTxns() const { return total_aborted_txns_; }
    size_t GetTotalInFlightTxns() const { return total_in_flight_txns_; }
    bool GetRestartAbortedTxns() const { return restart_aborted_txns_; }
    double GetArrivalRateTxnsPerSec() const { return arrival_rate_txns_per_sec_; }
    size_t GetTotalAbortsCount() const { return total_aborts_count_; }

    /// Lock-waiting-queue time series. Empty unless the run was asked to collect it.
    const WaitingQueueStats& GetWaitingQueueStats() const { return waiting_queue_stats_; }
    /// Set by the simulator after Run(); not a constructor argument, because a pruned workload
    /// builds a result without ever simulating and has nothing to report.
    void SetWaitingQueueStats(WaitingQueueStats stats) { waiting_queue_stats_ = std::move(stats); }
    size_t GetDeadlockAbortsCount() const { return deadlock_aborts_count_; }
    double GetDeadlockAbortPercentage() const {
        if (total_aborts_count_ == 0) return 0.0;
        return (static_cast<double>(deadlock_aborts_count_) / static_cast<double>(total_aborts_count_));
    }

    double GetTStart() const { return t_start_; }
    double GetTEnd() const { return t_end_; }
    double GetTCompletedUpTo() const { return t_completed_up_to_; }
    double GetTResolvedUpTo() const { return t_resolved_up_to_; }
    bool IsConverged() const { return is_converged_; }
    bool IsSaturated() const { return abort_rate_is_saturated_; }
    /// Terminal status as written to the status CSV and the plot data.
    std::string StatusString() const {
        if (simulation_killed_) return "SIMULATION_KILLED";
        if (abort_rate_is_saturated_) return "ABORT_SATURATED";
        if (is_converged_) return "CONVERGED";
        if (throughput_unfulfilled_) return "THROUGHPUT_UNFULFILLED";
        if (simulation_stopped_) return "SIMULATION_STOPPED";
        return "NOT_CONVERGED";
    }
    bool ThroughputUnfulfilled() const { return throughput_unfulfilled_; }
    /// The run hit the wall-clock budget. Reported like NOT_CONVERGED, under its own status.
    void MarkSimulationStopped() { simulation_stopped_ = true; }
    bool SimulationStopped() const { return simulation_stopped_; }
    /// The process was killed while simulating it (e.g. out of memory). Reported like a pruned
    /// ABORT_SATURATED workload, under its own status.
    void MarkSimulationKilled() { simulation_killed_ = true; }
    /// No finite latency to report: the queue grew without bound either way.
    bool LatencyIsUnbounded() const { return abort_rate_is_saturated_ || throughput_unfulfilled_; }
    bool AbortRateIsSaturated() const { return abort_rate_is_saturated_; }

    const std::vector<CategoryAnalysisResult<TxnCategoryT>>& GetCategoryResults() const { return category_results_; }
    std::vector<CategoryAnalysisResult<TxnCategoryT>>& GetCategoryResults() { return category_results_; }

    /**
     * @brief General Record method to process a transaction.
     *
     * Records full timeline data for all transactions and steady-state data for transactions within [t_start_, t_end_].
     * Propagates the recording request to the corresponding CategoryAnalysisResult based on category_index.
     *
     * @param txn Transaction pointer to record.
     * @param ref_start_ts Timestamp latency is measured from. 2PL passes
     *        start_timestamp (per attempt), Cockroach original_start_timestamp
     *        (retry-inclusive) -- the protocols measure different quantities,
     *        so the caller chooses.
     */
    template <typename TxnPtrT>
    void Record(const TxnPtrT& txn, double ref_start_ts) {
        if (!txn) return;
        size_t cat_idx = txn->category_index;
        if (cat_idx >= category_results_.size()) return;

        auto& res = category_results_[cat_idx];
        bool is_steady_state = (ref_start_ts >= t_start_ && ref_start_ts <= t_end_);

        if (txn->is_aborted) {
            res.RecordAborted(ref_start_ts, txn->attempt_count, is_steady_state);
            if (is_steady_state) total_aborted_txns_++;
        } else if (txn->end_timestamp.has_value()) {
            double latency = txn->end_timestamp.value() - ref_start_ts;
            res.RecordCompleted(ref_start_ts, latency, txn->attempt_count, is_steady_state);
            if (is_steady_state) total_completed_txns_++;
        } else {
            res.RecordInFlight(ref_start_ts, txn->attempt_count, is_steady_state);
            if (is_steady_state) total_in_flight_txns_++;
        }
    }

    /**
     * @brief Finalizes trend analysis for each transaction category.
     */
    void FinalizeAnalysis() {
        for (auto& res : category_results_) {
            res.AnalyzeTrends();
        }
    }

    bool ExportCsvForPlotting(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,throughput_txn_per_sec,"
                "expected_total_throughput_txn_per_sec,expected_throughput_txn_per_sec,"
                "throughput_shortfall_pct,t_start_ms,t_end_ms,t_completed_up_to_ms,t_resolved_up_to_ms,status\n";

        const std::string status_str = StatusString();

        const double bucket_seconds = kPlotBucketSizeMs / 1000.0;
        double plot_t_start = abort_rate_is_saturated_ ? 0.0 : t_start_;
        double plot_t_end = abort_rate_is_saturated_ ? total_simulation_time_ms_ : t_end_;

        double total_weight = 0.0;
        for (const auto& cat_res : category_results_) {
            total_weight += cat_res.GetWeight();
        }

        // Commits per bucket, indexed by the time each transaction committed. The recorded
        // datapoint carries the start timestamp and the latency, so the commit time is the sum.
        // Bucketing by the start timestamp instead -- as this used to -- reports what fraction
        // of an arrival cohort eventually committed, which is not the rate the database
        // delivered and reads far too high while a backlog is draining.
        std::map<uint64_t, std::map<size_t, size_t>> commits_by_bucket_cat;
        uint64_t max_global_bucket = 0;
        for (const auto& cat_res : category_results_) {
            for (const auto& pt : cat_res.GetAllCompletedDatapoints()) {
                const double commit_ts = pt.timestamp + pt.value;
                const uint64_t b = static_cast<uint64_t>(std::floor(commit_ts / kPlotBucketSizeMs));
                commits_by_bucket_cat[b][cat_res.GetCategoryIndex()]++;
                if (b > max_global_bucket) max_global_bucket = b;
            }
        }

        for (const auto& cat_res : category_results_) {
            std::map<uint64_t, std::pair<double, size_t>> lat_buckets;
            for (const auto& pt : cat_res.GetAllCompletedDatapoints()) {
                uint64_t b_idx = static_cast<uint64_t>(std::floor(pt.timestamp / kPlotBucketSizeMs));
                lat_buckets[b_idx].first += pt.value;
                lat_buckets[b_idx].second++;
                if (b_idx > max_global_bucket) max_global_bucket = b_idx;
            }

            std::map<uint64_t, std::pair<double, size_t>> abort_buckets;
            for (const auto& pt : cat_res.GetAllAttempt1AbortDatapoints()) {
                uint64_t b_idx = static_cast<uint64_t>(std::floor(pt.timestamp / kPlotBucketSizeMs));
                abort_buckets[b_idx].first += pt.value;
                abort_buckets[b_idx].second++;
                if (b_idx > max_global_bucket) max_global_bucket = b_idx;
            }

            const double expected_c = (total_weight > 0.0)
                ? arrival_rate_txns_per_sec_ * cat_res.GetWeight() / total_weight
                : 0.0;

            double last_valid_lat = 0.0;
            double last_valid_abort = 0.0;

            for (uint64_t b = 0; b <= max_global_bucket; ++b) {
                double bucket_ts = static_cast<double>(b) * kPlotBucketSizeMs;

                if (lat_buckets.count(b) > 0 && lat_buckets[b].second > 0) {
                    last_valid_lat = lat_buckets[b].first / static_cast<double>(lat_buckets[b].second);
                }
                if (abort_buckets.count(b) > 0 && abort_buckets[b].second > 0) {
                    last_valid_abort = abort_buckets[b].first / static_cast<double>(abort_buckets[b].second);
                }

                double current_lat = (lat_buckets.count(b) > 0 && lat_buckets[b].second > 0)
                    ? (lat_buckets[b].first / static_cast<double>(lat_buckets[b].second))
                    : last_valid_lat;
                double current_abort = (abort_buckets.count(b) > 0 && abort_buckets[b].second > 0)
                    ? (abort_buckets[b].first / static_cast<double>(abort_buckets[b].second))
                    : last_valid_abort;

                // Emitted for every bucket, whatever the run's outcome. Gating this on the
                // convergence window left a run that never converged with no throughput series
                // at all -- exactly the run whose throughput you want to look at.
                size_t commits = 0;
                auto it = commits_by_bucket_cat.find(b);
                if (it != commits_by_bucket_cat.end()) {
                    auto cit = it->second.find(cat_res.GetCategoryIndex());
                    if (cit != it->second.end()) commits = cit->second;
                }
                const double tp = static_cast<double>(commits) / bucket_seconds;

                file << cat_res.GetCategoryIndex() << ","
                     << bucket_ts << ","
                     << current_lat << ","
                     << current_abort << ","
                     << tp << ","
                     << arrival_rate_txns_per_sec_ << ","
                     << expected_c << ",";
                if (expected_c > 0.0) file << 100.0 * (expected_c - tp) / expected_c;
                file << "," << plot_t_start << ","
                     << plot_t_end << ","
                     << t_completed_up_to_ << ","
                     << t_resolved_up_to_ << "," << status_str << "\n";
            }
        }

        for (uint64_t b = 0; b <= max_global_bucket; ++b) {
            double bucket_ts = static_cast<double>(b) * kPlotBucketSizeMs;
            size_t commits = 0;
            auto it = commits_by_bucket_cat.find(b);
            if (it != commits_by_bucket_cat.end()) {
                for (const auto& [cat, n] : it->second) commits += n;
            }
            const double tp = static_cast<double>(commits) / bucket_seconds;
            file << "total," << bucket_ts << ",0,0,"
                 << tp << ","
                 << arrival_rate_txns_per_sec_ << ","
                 << arrival_rate_txns_per_sec_ << ",";
            if (arrival_rate_txns_per_sec_ > 0.0) {
                file << 100.0 * (arrival_rate_txns_per_sec_ - tp) / arrival_rate_txns_per_sec_;
            }
            file << "," << plot_t_start << ","
                 << plot_t_end << ","
                 << t_completed_up_to_ << ","
                 << t_resolved_up_to_ << "," << status_str << "\n";
        }

        file.close();
        return true;
    }

    bool ExportLatenciesCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latencies CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }

        for (const auto& cat_res : category_results_) {
            if (LatencyIsUnbounded()) {
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << "inf,inf,inf,inf,inf,inf,inf\n";
            } else {
                cat_res.ComputePercentiles();
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << cat_res.GetAverageLatencyMs() << ","
                     << cat_res.GetP25() << ","
                     << cat_res.GetP50() << ","
                     << cat_res.GetP75() << ","
                     << cat_res.GetP90() << ","
                     << cat_res.GetP99() << ","
                     << cat_res.GetP100() << "\n";
            }
        }

        file.close();
        return true;
    }

    bool ExportAbortRatesCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open abort rates CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,attempt,abort_probability\n";
        }

        for (const auto& cat_res : category_results_) {
            if (abort_rate_is_saturated_) {
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << 1 << ","
                     << 1.0 << "\n";
            } else {
                const auto& attempt_map = cat_res.GetSteadyStateAttemptStats();
                if (attempt_map.empty()) {
                    file << workload_name << ","
                         << cat_res.GetCategoryIndex() << ","
                         << 1 << ","
                         << 0.0 << "\n";
                } else {
                    for (const auto& [attempt_num, stat] : attempt_map) {
                        file << workload_name << ","
                             << cat_res.GetCategoryIndex() << ","
                             << attempt_num << ","
                             << stat.GetAbortRate() << "\n";
                    }
                }
            }
        }

        file.close();
        return true;
    }

    bool ExportThroughputCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open throughput CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,throughput_txn_per_sec,expected_throughput_txn_per_sec,completion_rate\n";
        }

        if (abort_rate_is_saturated_) {
            double sum_weights = 0.0;
            for (const auto& cat_res : category_results_) {
                sum_weights += cat_res.GetWeight();
            }
            for (const auto& cat_res : category_results_) {
                double proportion = (sum_weights > 0.0) ? (cat_res.GetWeight() / sum_weights) : 0.0;
                double expected_throughput = arrival_rate_txns_per_sec_ * proportion;
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << 0.0 << ","
                     << expected_throughput << ","
                     << 0.0 << "\n";
            }
            file << workload_name << ",total,0.0," << arrival_rate_txns_per_sec_ << ",0.0\n";
            file.close();
            return true;
        }

        double duration_sec = (t_end_ - t_start_) / 1000.0;
        double sum_weights = 0.0;
        for (const auto& cat_res : category_results_) {
            sum_weights += cat_res.GetWeight();
        }

        for (const auto& cat_res : category_results_) {
            double cat_throughput = (duration_sec > 0.0) ? (static_cast<double>(cat_res.GetSteadyStateCompletedCount()) / duration_sec) : 0.0;
            double proportion = (sum_weights > 0.0) ? (cat_res.GetWeight() / sum_weights) : 0.0;
            double expected_throughput = arrival_rate_txns_per_sec_ * proportion;
            double completion_rate = (expected_throughput > 0.0) ? (cat_throughput / expected_throughput) : 0.0;

            assert(completion_rate <= 10 && "Category completion rate must not exceed 10.0");

            file << workload_name << ","
                 << cat_res.GetCategoryIndex() << ","
                 << cat_throughput << ","
                 << expected_throughput << ","
                 << completion_rate << "\n";
        }

        double total_throughput = (duration_sec > 0.0) ? (static_cast<double>(total_completed_txns_) / duration_sec) : 0.0;
        double total_expected_throughput = arrival_rate_txns_per_sec_;
        double total_completion_rate = (total_expected_throughput > 0.0) ? (total_throughput / total_expected_throughput) : 0.0;

        assert(total_completion_rate <= 1.5 && "Total completion rate must not exceed 1.5");

        file << workload_name << ","
             << "total" << ","
             << total_throughput << ","
             << total_expected_throughput << ","
             << total_completion_rate << "\n";

        file.close();
        return true;
    }

    /**
     * @brief Writes the waiting-queue time series, one row per sample.
     *
     * Truncates rather than appends: this is a per-workload time series feeding a per-workload
     * plot, unlike the aggregate CSVs that collect one row per workload across a whole set.
     * Returns false and writes nothing when the run collected no samples.
     */
    bool ExportWaitingQueueStatsCsv(const std::string& csv_filepath,
                                    const std::string& workload_name = "") const {
        if (waiting_queue_stats_.empty()) return false;
        std::ofstream file(csv_filepath, std::ios::trunc);
        if (!file.is_open()) {
            std::cerr << "Failed to open waiting queue CSV file for writing: " << csv_filepath
                      << std::endl;
            return false;
        }
        file << WaitingQueueStats::CsvHeader() << "\n";
        for (const auto& s : waiting_queue_stats_.samples()) {
            file << workload_name << "," << s.time_ms << "," << s.total_locks << ","
                 << s.locks_with_waiters << "," << s.total_waiting_txns << "," << s.avg << ","
                 << s.p90 << "," << s.p99 << "," << s.p100 << "\n";
        }

        // Two whole-run reductions, appended after the time series so the file answers "how deep
        // did this get overall" without the reader having to aggregate the samples themselves.
        // They occupy the time column rather than a column of their own, which keeps the row shape
        // identical and makes them trivially skippable: anything reading the series parses that
        // column as a number and drops what does not parse.
        auto write_summary = [&](const char* label, const WaitingQueueStats::Summary& sum) {
            file << workload_name << "," << label << "," << sum.total_locks << ","
                 << sum.locks_with_waiters << "," << sum.total_waiting_txns << "," << sum.avg << ","
                 << sum.p90 << "," << sum.p99 << "," << sum.p100 << "\n";
        };
        write_summary("AVG", waiting_queue_stats_.Mean());
        write_summary("MAX", waiting_queue_stats_.Max());

        file.close();
        return true;
    }

    bool ExportStatusCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open status CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,status\n";
        }

        file << workload_name << "," << StatusString() << "\n";
        file.close();
        return true;
    }

    bool ExportStabilityTxnCountsCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open stability txn counts CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,total_txns,completed_txns\n";
        }

        for (const auto& cat_res : category_results_) {
            if (is_converged_) {
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << cat_res.GetSteadyStateTotalCount() << ","
                     << cat_res.GetSteadyStateCompletedCount() << "\n";
            } else {
                file << workload_name << ","
                     << cat_res.GetCategoryIndex() << ","
                     << -1 << ","
                     << -1 << "\n";
            }
        }

        file.close();
        return true;
    }

    bool ExportStabilityTxnsCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        return ExportStabilityTxnCountsCsv(csv_filepath, workload_name);
    }

    bool ExportDeadlockAbortsCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open deadlock aborts CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,total_aborts,deadlock_aborts,deadlock_abort_percentage\n";
        }

        file << workload_name << ","
             << total_aborts_count_ << ","
             << deadlock_aborts_count_ << ","
             << GetDeadlockAbortPercentage() << "\n";

        file.close();
        return true;
    }

private:
    double total_simulation_time_ms_{0.0};
    size_t total_generated_txns_{0};
    size_t total_completed_txns_{0};
    size_t total_aborted_txns_{0};
    size_t total_in_flight_txns_{0};
    bool restart_aborted_txns_{false};

    double t_start_{0.0};
    double t_end_{0.0};
    double arrival_rate_txns_per_sec_{0.0};
    double t_completed_up_to_{0.0};
    double t_resolved_up_to_{0.0};

    bool is_converged_{false};
    bool abort_rate_is_saturated_{false};
    /// Delivered throughput levelled off below the requested rate. Unlike saturation this
    /// leaves the abort rates as measured -- transactions were committing, just not fast
    /// enough -- but the queue is unbounded, so there is no finite latency to report.
    bool throughput_unfulfilled_{false};
    bool simulation_stopped_{false};
    bool simulation_killed_{false};

    size_t total_aborts_count_{0};
    size_t deadlock_aborts_count_{0};

    std::vector<CategoryAnalysisResult<TxnCategoryT>> category_results_;
    WaitingQueueStats waiting_queue_stats_;
};

}  // namespace sim_core

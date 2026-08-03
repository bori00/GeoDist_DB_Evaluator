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
#include "Transaction.h"
#include "TxnCategory.h"

struct DataPoint {
    double timestamp; // transaction start_timestamp
    double value;     // transaction latency (end_timestamp - start_timestamp)
};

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

/// Bucket size in milliseconds for timeline plotting exports.
constexpr double kPlotBucketSizeMs = 100.0;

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
    CategoryAnalysisResult(size_t index, TxnCategory cat, double weight)
        : category_index_(index), category_(std::move(cat)), weight_(weight) {}

    // Property getters
    size_t GetCategoryIndex() const { return category_index_; }
    const TxnCategory& GetCategory() const { return category_; }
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
        std::sort(latencies.begin(), latencies.end());

        auto calc_percentile = [&](double pct) -> double {
            if (latencies.empty()) return -1.0;
            if (pct <= 0.0) return latencies.front();
            if (pct >= 100.0) return latencies.back();
            double rank = (pct / 100.0) * (latencies.size() - 1);
            size_t lower = static_cast<size_t>(std::floor(rank));
            size_t upper = static_cast<size_t>(std::ceil(rank));
            double weight = rank - lower;
            return latencies[lower] * (1.0 - weight) + latencies[upper] * weight;
        };

        p25_ = calc_percentile(25.0);
        p50_ = calc_percentile(50.0);
        p75_ = calc_percentile(75.0);
        p90_ = calc_percentile(90.0);
        p99_ = calc_percentile(99.0);
        p100_ = calc_percentile(100.0);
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
    TxnCategory category_;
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

class SimulationResult {
public:
    SimulationResult() = default;

    SimulationResult(double total_sim_time_ms,
                     size_t total_gen_txns,
                     bool restart_aborted,
                     double t_start_ms,
                     double t_end_ms,
                     double arrival_rate_txns_per_sec,
                     const std::vector<std::pair<TxnCategory, double>>& categories,
                     bool abort_rate_is_saturated = false,
                     bool is_converged = false)
        : total_simulation_time_ms_(total_sim_time_ms),
          total_generated_txns_(total_gen_txns),
          restart_aborted_txns_(restart_aborted),
          t_start_(t_start_ms),
          t_end_(t_end_ms),
          arrival_rate_txns_per_sec_(arrival_rate_txns_per_sec),
          abort_rate_is_saturated_(abort_rate_is_saturated),
          is_converged_(is_converged) {
        category_results_.reserve(categories.size());
        for (size_t i = 0; i < categories.size(); ++i) {
            category_results_.emplace_back(i, categories[i].first, categories[i].second);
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

    double GetTStart() const { return t_start_; }
    double GetTEnd() const { return t_end_; }
    bool IsConverged() const { return is_converged_; }
    bool IsSaturated() const { return abort_rate_is_saturated_; }
    bool AbortRateIsSaturated() const { return abort_rate_is_saturated_; }

    const std::vector<CategoryAnalysisResult>& GetCategoryResults() const { return category_results_; }
    std::vector<CategoryAnalysisResult>& GetCategoryResults() { return category_results_; }

    /**
     * @brief General Record method to process a transaction.
     *
     * Records full timeline data for all transactions and steady-state data for transactions within [t_start_, t_end_].
     * Propagates the recording request to the corresponding CategoryAnalysisResult based on category_index.
     *
     * @param txn Transaction pointer to record.
     */
    void Record(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;
        size_t cat_idx = txn->category_index;
        if (cat_idx >= category_results_.size()) return;

        auto& res = category_results_[cat_idx];
        bool is_steady_state = (txn->start_timestamp >= t_start_ && txn->start_timestamp <= t_end_);

        if (txn->is_aborted) {
            res.RecordAborted(txn->start_timestamp, txn->attempt_count, is_steady_state);
            if (is_steady_state) total_aborted_txns_++;
        } else if (txn->end_timestamp.has_value()) {
            double latency = txn->end_timestamp.value() - txn->start_timestamp;
            res.RecordCompleted(txn->start_timestamp, latency, txn->attempt_count, is_steady_state);
            if (is_steady_state) total_completed_txns_++;
        } else {
            res.RecordInFlight(txn->start_timestamp, txn->attempt_count, is_steady_state);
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

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,throughput_txn_per_sec,expected_total_throughput_txn_per_sec,t_start_ms,t_end_ms\n";

        std::map<uint64_t, double> total_tp_bucket_map;
        std::set<uint64_t> complete_buckets;
        uint64_t max_global_bucket = 0;

        double plot_t_start = abort_rate_is_saturated_ ? 0.0 : t_start_;
        double plot_t_end = abort_rate_is_saturated_ ? total_simulation_time_ms_ : t_end_;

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

            uint64_t max_b = max_global_bucket;
            double last_valid_lat = 0.0;
            double last_valid_abort = 0.0;

            for (uint64_t b = 0; b <= max_b; ++b) {
                double bucket_ts = static_cast<double>(b) * kPlotBucketSizeMs;
                double bucket_end_ts = static_cast<double>(b + 1) * kPlotBucketSizeMs;
                bool is_complete_bucket = (bucket_end_ts <= plot_t_end);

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

                double tp = (is_complete_bucket && lat_buckets.count(b) > 0)
                    ? (static_cast<double>(lat_buckets[b].second) / (kPlotBucketSizeMs / 1000.0))
                    : 0.0;

                if (is_complete_bucket) {
                    total_tp_bucket_map[b] += tp;
                    complete_buckets.insert(b);
                }

                file << cat_res.GetCategoryIndex() << ","
                     << bucket_ts << ","
                     << current_lat << ","
                     << current_abort << ","
                     << tp << ","
                     << arrival_rate_txns_per_sec_ << ","
                     << plot_t_start << ","
                     << plot_t_end << "\n";
            }
        }

        for (uint64_t b : complete_buckets) {
            double bucket_ts = static_cast<double>(b) * kPlotBucketSizeMs;
            double tp = total_tp_bucket_map[b];
            file << "total,"
                 << bucket_ts << ",0,0,"
                 << tp << ","
                 << arrival_rate_txns_per_sec_ << ","
                 << plot_t_start << ","
                 << plot_t_end << "\n";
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
            if (abort_rate_is_saturated_) {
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

            // TODO(bori00): verify, why do we reach such high completion rates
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

        std::string status_str = "NOT_CONVERGED";
        if (abort_rate_is_saturated_) {
            status_str = "ABORT_SATURATED";
        } else if (is_converged_) {
            status_str = "CONVERGED";
        }

        file << workload_name << "," << status_str << "\n";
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

    void PrintSummary() const {
        double duration_sec = (t_end_ - t_start_) / 1000.0;
        double total_throughput = (duration_sec > 0.0) ? (static_cast<double>(total_completed_txns_) / duration_sec) : 0.0;
        double total_expected_throughput = arrival_rate_txns_per_sec_;
        double total_completion_rate = (total_expected_throughput > 0.0) ? (total_throughput / total_expected_throughput) : 0.0;

        double sum_weights = 0.0;
        for (const auto& cat_res : category_results_) {
            sum_weights += cat_res.GetWeight();
        }

        std::cout << "\n====================================================\n";
        std::cout << "               2PL SIMULATION RESULTS               \n";
        std::cout << "====================================================\n";
        std::cout << "Simulation Duration : " << total_simulation_time_ms_ << " ms\n";
        std::cout << "Steady-State Window : [" << t_start_ << ", " << t_end_ << "] ms (" << duration_sec << " s)\n";
        std::cout << "Restart Aborted Txns: " << (restart_aborted_txns_ ? "TRUE" : "FALSE") << "\n";
        std::cout << "Total Generated Txns: " << total_generated_txns_ << "\n";
        std::cout << "Total Completed Txns: " << total_completed_txns_ << "\n";
        std::cout << "Total Aborted Txns  : " << total_aborted_txns_ << "\n";
        std::cout << "Total In-Flight Txns: " << total_in_flight_txns_ << "\n";
        std::cout << "Total Throughput    : " << total_throughput << " txns/sec (Expected: " << total_expected_throughput << " txns/sec, Completion Rate: " << (total_completion_rate * 100.0) << "%)\n";
        std::cout << "Performance Status  : " << (abort_rate_is_saturated_ ? "SATURATED (Abort Rate > 0.99)" : (is_converged_ ? "CONVERGED (Stable Latency & Abort Rate)" : "DIVERGING (Upward Latency or Abort Rate Trend)")) << "\n";

        for (size_t i = 0; i < category_results_.size(); ++i) {
            const auto& m = category_results_[i];
            m.ComputePercentiles();
            double cat_throughput = (duration_sec > 0.0) ? (static_cast<double>(m.GetSteadyStateCompletedCount()) / duration_sec) : 0.0;
            double proportion = (sum_weights > 0.0) ? (m.GetWeight() / sum_weights) : 0.0;
            double expected_cat_tp = arrival_rate_txns_per_sec_ * proportion;
            double cat_comp_rate = (expected_cat_tp > 0.0) ? (cat_throughput / expected_cat_tp) : 0.0;

            std::cout << "\n--- Category #" << i << " (Weight: " << m.GetWeight() << ") ---\n";
            std::cout << "  No Locks 1 Lat Spec: " << m.GetCategory().no_locks_1_latency_ms << " ms\n";
            std::cout << "  Read Latency Spec  : " << m.GetCategory().read_only_locks_latency_ms << " ms\n";
            std::cout << "  Write Latency Spec : " << m.GetCategory().read_write_locks_latency_ms << " ms\n";
            std::cout << "  Total Txns        : " << m.GetSteadyStateTotalCount() << "\n";
            std::cout << "  Completed Txns    : " << m.GetSteadyStateCompletedCount() << "\n";
            std::cout << "  Category Throughput: " << cat_throughput << " txns/sec (Expected: " << expected_cat_tp << " txns/sec, Completion Rate: " << (cat_comp_rate * 100.0) << "%)\n";
            std::cout << "  Avg Latency       : " << (abort_rate_is_saturated_ ? "inf" : std::to_string(m.GetAverageLatencyMs())) << " ms\n";
            std::cout << "  p25 Latency       : " << m.GetP25() << " ms\n";
            std::cout << "  p50 Latency       : " << (abort_rate_is_saturated_ ? "inf" : std::to_string(m.GetP50())) << " ms\n";
            std::cout << "  p75 Latency       : " << m.GetP75() << " ms\n";
            std::cout << "  p90 Latency       : " << m.GetP90() << " ms\n";
            std::cout << "  p99 Latency       : " << (abort_rate_is_saturated_ ? "inf" : std::to_string(m.GetP99())) << " ms\n";
            std::cout << "  p100 Latency      : " << m.GetP100() << " ms\n";
            std::cout << "  Latency Trend     : " << (m.IsLatencyIncreasingTrend() ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
            std::cout << "  Abort Rate Trend  : " << (m.IsAbortRateIncreasingTrend() ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
        }
        std::cout << "====================================================\n";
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

    bool is_converged_{false};
    bool abort_rate_is_saturated_{false};

    std::vector<CategoryAnalysisResult> category_results_;
};

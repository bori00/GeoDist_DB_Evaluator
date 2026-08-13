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
#include "Transaction.h"
#include "TxnCategory.h"

struct DataPoint {
    double timestamp; // transaction start_timestamp
    double value;     // transaction latency or value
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

    double sum_t = 0.0, sum_x = 0.0;
    for (const auto& pt : data) {
        sum_t += pt.timestamp;
        sum_x += pt.value;
    }
    double mean_t = sum_t / n;
    double mean_x = sum_x / n;

    double num = 0.0, den = 0.0;
    for (const auto& pt : data) {
        num += (pt.timestamp - mean_t) * (pt.value - mean_x);
        den += (pt.timestamp - mean_t) * (pt.timestamp - mean_t);
    }

    if (den == 0.0) return false;

    double beta1 = num / den;
    if (beta1 <= 0.0) return false;

    double rss = 0.0;
    for (const auto& pt : data) {
        double pred = mean_x + beta1 * (pt.timestamp - mean_t);
        double res = pt.value - pred;
        rss += res * res;
    }

    double df = static_cast<double>(n - 2);
    if (df <= 0.0) return false;
    double residual_variance = rss / df;
    double se_beta1 = std::sqrt(residual_variance / den);

    if (se_beta1 == 0.0) return true;

    double t_stat = beta1 / se_beta1;
    double t_critical = (df > 10.0 ? 1.73 : 2.0);

    return t_stat >= t_critical;
}

class AttemptStats {
public:
    AttemptStats() = default;

    void RecordCompleted(double latency_ms, bool is_steady_state) {
        if (is_steady_state) {
            steady_state_completed_count_++;
            steady_state_latencies_.push_back(latency_ms);
        }
    }

    void RecordAborted(bool is_steady_state) {
        if (is_steady_state) {
            steady_state_aborted_count_++;
        }
    }

    size_t GetSteadyStateCompletedCount() const { return steady_state_completed_count_; }
    size_t GetSteadyStateAbortedCount() const { return steady_state_aborted_count_; }
    size_t GetSteadyStateTotalCount() const { return steady_state_completed_count_ + steady_state_aborted_count_; }

    double GetAbortRate() const {
        size_t total = GetSteadyStateTotalCount();
        if (total == 0) return 0.0;
        return static_cast<double>(steady_state_aborted_count_) / static_cast<double>(total);
    }

    const std::vector<double>& GetSteadyStateLatencies() const { return steady_state_latencies_; }

private:
    size_t steady_state_completed_count_{0};
    size_t steady_state_aborted_count_{0};
    std::vector<double> steady_state_latencies_;
};

class PercentileCalculator {
public:
    explicit PercentileCalculator(const std::vector<double>& data) {
        if (!data.empty()) {
            sorted_data_ = data;
            std::sort(sorted_data_.begin(), sorted_data_.end());
        }
    }

    double GetPercentile(double p) const {
        if (sorted_data_.empty()) return 0.0;
        if (p <= 0.0) return sorted_data_.front();
        if (p >= 100.0) return sorted_data_.back();

        double rank = (p / 100.0) * (sorted_data_.size() - 1);
        size_t lower_idx = static_cast<size_t>(std::floor(rank));
        size_t upper_idx = static_cast<size_t>(std::ceil(rank));

        if (lower_idx == upper_idx) return sorted_data_[lower_idx];

        double weight = rank - lower_idx;
        return sorted_data_[lower_idx] * (1.0 - weight) + sorted_data_[upper_idx] * weight;
    }

private:
    std::vector<double> sorted_data_;
};

/**
 * @brief Analysis result container tracking throughput, latency percentiles, and abort rates for a transaction category.
 */
class CategoryAnalysisResult {
public:
    CategoryAnalysisResult() = default;
    CategoryAnalysisResult(size_t index, TxnCategory category, double weight)
        : category_index_(index), category_(std::move(category)), weight_(weight) {}

    size_t GetCategoryIndex() const { return category_index_; }
    const TxnCategory& GetCategory() const { return category_; }
    double GetWeight() const { return weight_; }

    void RecordCompleted(double start_ts, double latency_ms, int attempt_num, bool is_steady_state) {
        all_completed_datapoints_.push_back(DataPoint{start_ts, latency_ms});
        attempt_stats_map_[attempt_num].RecordCompleted(latency_ms, is_steady_state);
        if (is_steady_state) {
            steady_state_completed_latencies_.push_back(latency_ms);
        }
    }

    void RecordAborted(double start_ts, int attempt_num, bool is_steady_state) {
        if (attempt_num == 1) {
            all_attempt1_abort_datapoints_.push_back(DataPoint{start_ts, 1.0});
        }
        attempt_stats_map_[attempt_num].RecordAborted(is_steady_state);
    }

    void RecordInFlight(double start_ts, int attempt_num, bool is_steady_state) {
        (void)start_ts; (void)attempt_num; (void)is_steady_state;
    }

    const std::vector<DataPoint>& GetAllCompletedDatapoints() const { return all_completed_datapoints_; }
    const std::vector<DataPoint>& GetAllAttempt1AbortDatapoints() const { return all_attempt1_abort_datapoints_; }
    const std::map<int, AttemptStats>& GetSteadyStateAttemptStats() const { return attempt_stats_map_; }

    void AnalyzeTrends() {
        auto bucketed_lat = aggregate_into_time_buckets(all_completed_datapoints_, 100.0);
        latency_trend_increasing_ = is_significantly_increasing_time_aware(bucketed_lat);

        auto bucketed_ab = aggregate_into_time_buckets(all_attempt1_abort_datapoints_, 100.0);
        abort_trend_increasing_ = is_significantly_increasing_time_aware(bucketed_ab);
    }

    bool IsLatencyTrendIncreasing() const { return latency_trend_increasing_; }
    bool IsAbortTrendIncreasing() const { return abort_trend_increasing_; }

    void ComputePercentiles() const {
        if (percentiles_computed_) return;
        PercentileCalculator calc(steady_state_completed_latencies_);
        p25_ = calc.GetPercentile(25.0);
        p50_ = calc.GetPercentile(50.0);
        p75_ = calc.GetPercentile(75.0);
        p90_ = calc.GetPercentile(90.0);
        p99_ = calc.GetPercentile(99.0);
        p100_ = calc.GetPercentile(100.0);

        if (!steady_state_completed_latencies_.empty()) {
            double sum = 0.0;
            for (double l : steady_state_completed_latencies_) sum += l;
            avg_latency_ = sum / static_cast<double>(steady_state_completed_latencies_.size());
        }
        percentiles_computed_ = true;
    }

    double GetAverageLatencyMs() const { ComputePercentiles(); return avg_latency_; }
    double GetP25() const { ComputePercentiles(); return p25_; }
    double GetP50() const { ComputePercentiles(); return p50_; }
    double GetP75() const { ComputePercentiles(); return p75_; }
    double GetP90() const { ComputePercentiles(); return p90_; }
    double GetP99() const { ComputePercentiles(); return p99_; }
    double GetP100() const { ComputePercentiles(); return p100_; }

private:
    size_t category_index_{0};
    TxnCategory category_;
    double weight_{0.0};

    std::vector<DataPoint> all_completed_datapoints_;
    std::vector<DataPoint> all_attempt1_abort_datapoints_;
    std::map<int, AttemptStats> attempt_stats_map_;
    std::vector<double> steady_state_completed_latencies_;

    bool latency_trend_increasing_{false};
    bool abort_trend_increasing_{false};

    mutable bool percentiles_computed_{false};
    mutable double avg_latency_{0.0};
    mutable double p25_{0.0};
    mutable double p50_{0.0};
    mutable double p75_{0.0};
    mutable double p90_{0.0};
    mutable double p99_{0.0};
    mutable double p100_{0.0};
};

/**
 * @brief Comprehensive simulation result container holding overall and per-category transaction statistics,
 *        steady-state window boundaries [t_start, t_end], convergence status, and CSV exporters.
 */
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

    void Record(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;
        size_t cat_idx = txn->category_index;
        if (cat_idx >= category_results_.size()) return;

        auto& res = category_results_[cat_idx];
        bool is_steady_state = (txn->start_timestamp >= t_start_ && txn->start_timestamp <= t_end_);

        if (txn->status == TxnStatus::ABORTED) {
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

    void FinalizeAnalysis() {
        for (auto& res : category_results_) {
            res.AnalyzeTrends();
        }
    }

    bool ExportCsvForPlotting(const std::string& csv_filepath) const {
        constexpr double kPlotBucketSizeMs = 100.0;
        std::ofstream file(csv_filepath);
        if (!file.is_open()) return false;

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
        if (!file.is_open()) return false;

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
        if (!file.is_open()) return false;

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
        if (!file.is_open()) return false;

        if (needs_header) {
            file << "workload,txn_index,throughput\n";
        }

        double duration_sec = (t_end_ - t_start_) / 1000.0;

        if (abort_rate_is_saturated_ || duration_sec <= 0.0) {
            for (const auto& cat_res : category_results_) {
                file << workload_name << "," << cat_res.GetCategoryIndex() << ",0\n";
            }
            file << workload_name << ",total,0\n";
        } else {
            double total_throughput = 0.0;
            for (const auto& cat_res : category_results_) {
                size_t comp_count = 0;
                for (const auto& [att, stat] : cat_res.GetSteadyStateAttemptStats()) {
                    comp_count += stat.GetSteadyStateCompletedCount();
                }
                double tp = static_cast<double>(comp_count) / duration_sec;
                total_throughput += tp;
                file << workload_name << "," << cat_res.GetCategoryIndex() << "," << tp << "\n";
            }
            file << workload_name << ",total," << total_throughput << "\n";
        }

        file.close();
        return true;
    }

    bool ExportStatusCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) return false;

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

    bool ExportStabilityTxnsCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) return false;

        if (needs_header) {
            file << "workload,txn_index,txns_in_stability_window\n";
        }

        for (const auto& cat_res : category_results_) {
            size_t txns_in_window = 0;
            if (!abort_rate_is_saturated_) {
                for (const auto& [attempt_num, stat] : cat_res.GetSteadyStateAttemptStats()) {
                    txns_in_window += stat.GetSteadyStateTotalCount();
                }
            }
            file << workload_name << "," << cat_res.GetCategoryIndex() << "," << txns_in_window << "\n";
        }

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
    bool abort_rate_is_saturated_{false};
    bool is_converged_{false};

    std::vector<CategoryAnalysisResult> category_results_;
};

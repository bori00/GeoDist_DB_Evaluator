#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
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

struct CategoryAnalysisResult {
    size_t category_index{0};
    TxnCategory category;
    double weight{0.0};

    size_t total_count{0};
    size_t completed_count{0};
    size_t aborted_count{0};
    size_t in_flight_count{0};

    struct AttemptStats {
        size_t total_attempts{0};
        size_t aborted_attempts{0};

        double GetAbortRate() const {
            if (total_attempts == 0) return 0.0;
            return static_cast<double>(aborted_attempts) / static_cast<double>(total_attempts);
        }
    };

    std::map<int, AttemptStats> attempt_stats;

    std::vector<DataPoint> completed_datapoints;
    std::vector<DataPoint> all_txn_abort_datapoints;
    bool is_increasing_trend{false};
    bool is_abort_rate_increasing_trend{false};

    mutable double avg_latency{-1.0};
    mutable double p25{-1.0};
    mutable double p50{-1.0};
    mutable double p75{-1.0};
    mutable double p90{-1.0};
    mutable double p99{-1.0};
    mutable double p100{-1.0};

    double GetAbortRate() const {
        if (total_count == 0) return 0.0;
        return static_cast<double>(aborted_count) / static_cast<double>(total_count);
    }

    double GetAverageLatencyMs() const {
        if (avg_latency != -1.0) return avg_latency;

        if (completed_datapoints.empty()) {
            avg_latency = 0.0;
            return avg_latency;
        }

        double sum = 0.0;
        for (const auto& pt : completed_datapoints) {
            sum += pt.value;
        }
        avg_latency = sum / static_cast<double>(completed_datapoints.size());
        return avg_latency;
    }

    void ComputePercentiles() const {
        if (p25 != -1.0) return; // Cached

        if (completed_datapoints.empty()) {
            p25 = p50 = p75 = p90 = p99 = p100 = -1.0;
            return;
        }

        std::vector<double> latencies;
        latencies.reserve(completed_datapoints.size());
        for (const auto& pt : completed_datapoints) {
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

        p25 = calc_percentile(25.0);
        p50 = calc_percentile(50.0);
        p75 = calc_percentile(75.0);
        p90 = calc_percentile(90.0);
        p99 = calc_percentile(99.0);
        p100 = calc_percentile(100.0);
    }

    double GetP25() const { ComputePercentiles(); return p25; }
    double GetP50() const { ComputePercentiles(); return p50; }
    double GetP75() const { ComputePercentiles(); return p75; }
    double GetP90() const { ComputePercentiles(); return p90; }
    double GetP99() const { ComputePercentiles(); return p99; }
    double GetP100() const { ComputePercentiles(); return p100; }
};

class SimulationResult {
public:
    double total_simulation_time_ms{0.0};
    size_t total_generated_txns{0};
    size_t total_completed_txns{0};
    size_t total_aborted_txns{0};
    size_t total_in_flight_txns{0};
    bool restart_aborted_txns{false};

    double t_start{0.0};
    double t_end{0.0};

    bool is_converged{false}; // True if no category exhibits a statistically significant upward latency or abort rate trend

    std::vector<CategoryAnalysisResult> category_results;

    bool ExportCsvForPlotting(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";

        for (const auto& cat_res : category_results) {
            auto bucketed_lat = aggregate_into_time_buckets(cat_res.completed_datapoints, 100.0);
            auto bucketed_abort = aggregate_into_time_buckets(cat_res.all_txn_abort_datapoints, 100.0);

            std::map<double, std::pair<double, double>> bucket_map;
            for (const auto& pt : bucketed_lat) {
                bucket_map[pt.timestamp].first = pt.value;
            }
            for (const auto& pt : bucketed_abort) {
                bucket_map[pt.timestamp].second = pt.value;
            }

            for (const auto& [ts, stat] : bucket_map) {
                file << cat_res.category_index << ","
                     << ts << ","
                     << stat.first << ","
                     << stat.second << ","
                     << t_start << ","
                     << t_end << "\n";
            }
        }

        file.close();
        std::cout << "Exported 100ms bucket averages to CSV: " << csv_filepath << std::endl;
        return true;
    }

    bool ExportLatenciesCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool file_exists = std::filesystem::exists(csv_filepath);
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latencies CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (!file_exists || std::filesystem::file_size(csv_filepath) == 0) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }

        for (const auto& cat_res : category_results) {
            cat_res.ComputePercentiles();
            file << workload_name << ","
                 << cat_res.category_index << ","
                 << cat_res.GetAverageLatencyMs() << ","
                 << cat_res.p25 << ","
                 << cat_res.p50 << ","
                 << cat_res.p75 << ","
                 << cat_res.p90 << ","
                 << cat_res.p99 << ","
                 << cat_res.p100 << "\n";
        }

        file.close();
        return true;
    }

    bool ExportAbortRatesCsv(const std::string& csv_filepath, const std::string& workload_name = "") const {
        bool file_exists = std::filesystem::exists(csv_filepath);
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open abort rates CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (!file_exists || std::filesystem::file_size(csv_filepath) == 0) {
            file << "workload,txn_index,attempt,abort_probability\n";
        }

        for (const auto& cat_res : category_results) {
            if (cat_res.attempt_stats.empty()) {
                file << workload_name << ","
                     << cat_res.category_index << ","
                     << 1 << ","
                     << 0.0 << "\n";
            } else {
                for (const auto& [attempt_num, stat] : cat_res.attempt_stats) {
                    file << workload_name << ","
                         << cat_res.category_index << ","
                         << attempt_num << ","
                         << stat.GetAbortRate() << "\n";
                }
            }
        }

        file.close();
        return true;
    }

    void PrintSummary() const {
        std::cout << "\n====================================================\n";
        std::cout << "               2PL SIMULATION RESULTS               \n";
        std::cout << "====================================================\n";
        std::cout << "Simulation Duration : " << total_simulation_time_ms << " ms\n";
        std::cout << "Restart Aborted Txns: " << (restart_aborted_txns ? "TRUE" : "FALSE") << "\n";
        std::cout << "Total Generated Txns: " << total_generated_txns << "\n";
        std::cout << "Total Completed Txns: " << total_completed_txns << "\n";
        std::cout << "Total Aborted Txns  : " << total_aborted_txns << "\n";
        std::cout << "Total In-Flight Txns: " << total_in_flight_txns << "\n";
        std::cout << "Performance Status  : " << (is_converged ? "CONVERGED (Stable Latency & Abort Rate)" : "DIVERGING (Upward Latency or Abort Rate Trend)") << "\n";

        for (size_t i = 0; i < category_results.size(); ++i) {
            const auto& m = category_results[i];
            m.ComputePercentiles();
            std::cout << "\n--- Category #" << i << " (Weight: " << m.weight << ") ---\n";
            std::cout << "  No Locks 1 Lat Spec: " << m.category.no_locks_1_latency_ms << " ms\n";
            std::cout << "  Read Latency Spec  : " << m.category.read_only_locks_latency_ms << " ms\n";
            std::cout << "  Write Latency Spec : " << m.category.read_write_locks_latency_ms << " ms\n";
            std::cout << "  Total Txns        : " << m.total_count << "\n";
            std::cout << "  Completed Txns    : " << m.completed_count << "\n";
            std::cout << "  Aborted Txns      : " << m.aborted_count << "\n";
            std::cout << "  Abort Rate        : " << (m.GetAbortRate() * 100.0) << " %\n";
            std::cout << "  Avg Latency       : " << m.GetAverageLatencyMs() << " ms\n";
            std::cout << "  p25 Latency       : " << m.p25 << " ms\n";
            std::cout << "  p50 Latency       : " << m.p50 << " ms\n";
            std::cout << "  p75 Latency       : " << m.p75 << " ms\n";
            std::cout << "  p90 Latency       : " << m.p90 << " ms\n";
            std::cout << "  p99 Latency       : " << m.p99 << " ms\n";
            std::cout << "  p100 Latency      : " << m.p100 << " ms\n";
            std::cout << "  Latency Trend     : " << (m.is_increasing_trend ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
            std::cout << "  Abort Rate Trend  : " << (m.is_abort_rate_increasing_trend ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
        }
        std::cout << "====================================================\n";
    }
};

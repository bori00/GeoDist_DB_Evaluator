#pragma once

#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <map>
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

    std::vector<DataPoint> completed_datapoints;
    bool is_increasing_trend{false};

    double GetAbortRate() const {
        if (total_count == 0) return 0.0;
        return static_cast<double>(aborted_count) / static_cast<double>(total_count);
    }

    double GetAverageLatencyMs() const {
        if (completed_datapoints.empty()) return 0.0;
        double sum = 0.0;
        for (const auto& pt : completed_datapoints) {
            sum += pt.value;
        }
        return sum / completed_datapoints.size();
    }
};

class SimulationResult {
public:
    double total_simulation_time_ms{0.0};
    size_t total_generated_txns{0};
    size_t total_completed_txns{0};
    size_t total_aborted_txns{0};
    size_t total_in_flight_txns{0};

    double t_start{0.0};
    double t_end{0.0};

    bool is_converged{false}; // True if no category exhibits a statistically significant upward latency trend

    std::vector<CategoryAnalysisResult> category_results;

    bool ExportCsv(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,t_start_ms,t_end_ms\n";

        for (const auto& cat_res : category_results) {
            auto bucketed = aggregate_into_time_buckets(cat_res.completed_datapoints, 100.0);
            for (const auto& pt : bucketed) {
                file << cat_res.category_index << ","
                     << pt.timestamp << ","
                     << pt.value << ","
                     << t_start << ","
                     << t_end << "\n";
            }
        }

        file.close();
        std::cout << "Exported 100ms bucket averages to CSV: " << csv_filepath << std::endl;
        return true;
    }

    void PrintSummary() const {
        std::cout << "\n====================================================\n";
        std::cout << "               2PL SIMULATION RESULTS               \n";
        std::cout << "====================================================\n";
        std::cout << "Simulation Duration : " << total_simulation_time_ms << " ms\n";
        std::cout << "Total Generated Txns: " << total_generated_txns << "\n";
        std::cout << "Total Completed Txns: " << total_completed_txns << "\n";
        std::cout << "Total Aborted Txns  : " << total_aborted_txns << "\n";
        std::cout << "Total In-Flight Txns: " << total_in_flight_txns << "\n";
        std::cout << "Performance Status  : " << (is_converged ? "CONVERGED (Stable Latency)" : "DIVERGING (Upward Latency Trend)") << "\n";

        for (size_t i = 0; i < category_results.size(); ++i) {
            const auto& m = category_results[i];
            std::cout << "\n--- Category #" << i << " (Weight: " << m.weight << ") ---\n";
            std::cout << "  Read Latency Spec : " << m.category.read_only_locks_latency_ms << " ms\n";
            std::cout << "  Write Latency Spec: " << m.category.read_write_locks_latency_ms << " ms\n";
            std::cout << "  Total Txns        : " << m.total_count << "\n";
            std::cout << "  Completed Txns    : " << m.completed_count << "\n";
            std::cout << "  Aborted Txns      : " << m.aborted_count << "\n";
            std::cout << "  Abort Rate        : " << (m.GetAbortRate() * 100.0) << " %\n";
            std::cout << "  Avg Latency       : " << m.GetAverageLatencyMs() << " ms\n";
            std::cout << "  Trend Status      : " << (m.is_increasing_trend ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
        }
        std::cout << "====================================================\n";
    }
};

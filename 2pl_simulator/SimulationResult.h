#pragma once

#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "TxnCategory.h"

struct BucketCategoryMetrics {
    size_t completed_count{0};
    size_t aborted_count{0};
    std::vector<double> latencies_ms;

    double GetAverageLatencyMs() const {
        if (latencies_ms.empty()) return 0.0;
        double sum = 0.0;
        for (double l : latencies_ms) {
            sum += l;
        }
        return sum / latencies_ms.size();
    }
};

struct Bucket {
    size_t bucket_index{0};
    double start_time_ms{0.0};
    double end_time_ms{0.0};

    // Metrics for each category in this bucket
    std::vector<BucketCategoryMetrics> category_metrics;
};

class SimulationResult {
public:
    double X_bucket_duration_ms{0.0};
    double slowest_no_lock_latency_ms{0.0};

    bool is_converged{false};
    size_t convergence_bucket_index{0};

    std::vector<Bucket> buckets;

    // Aggregated metrics of the 3 consecutive converged buckets (if converged)
    std::vector<BucketCategoryMetrics> aggregated_last_3_buckets;

    bool ExportCsv(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "bucket_index,category_index,bucket_start_ms,bucket_end_ms,completed_count,aborted_count,avg_latency_ms\n";

        for (const auto& bucket : buckets) {
            for (size_t c = 0; c < bucket.category_metrics.size(); ++c) {
                const auto& m = bucket.category_metrics[c];
                file << bucket.bucket_index << ","
                     << c << ","
                     << bucket.start_time_ms << ","
                     << bucket.end_time_ms << ","
                     << m.completed_count << ","
                     << m.aborted_count << ","
                     << m.GetAverageLatencyMs() << "\n";
            }
        }

        file.close();
        std::cout << "Exported per-category per-bucket average latencies to CSV: " << csv_filepath << std::endl;
        return true;
    }

    void PrintSummary() const {
        std::cout << "\n====================================================\n";
        std::cout << "               2PL SIMULATION RESULTS               \n";
        std::cout << "====================================================\n";
        std::cout << "Slowest No-Lock Txn Latency : " << slowest_no_lock_latency_ms << " ms\n";
        std::cout << "Bucket Duration (X = 5 * Latency): " << X_bucket_duration_ms << " ms\n";
        std::cout << "Status                       : " << (is_converged ? "CONVERGED" : "DIVERGING") << "\n";

        if (is_converged) {
            std::cout << "Convergence Bucket Index    : Bucket " << convergence_bucket_index
                      << " (Covering Buckets " << (convergence_bucket_index - 2) << ", "
                      << (convergence_bucket_index - 1) << ", " << convergence_bucket_index << ")\n";

            std::cout << "\n--- Aggregated Results of Last 3 Buckets ---\n";
            for (size_t c = 0; c < aggregated_last_3_buckets.size(); ++c) {
                const auto& m = aggregated_last_3_buckets[c];
                double total = static_cast<double>(m.completed_count + m.aborted_count);
                double abort_rate = total > 0 ? (static_cast<double>(m.aborted_count) / total * 100.0) : 0.0;

                std::cout << "  Category #" << c << ":\n";
                std::cout << "    Completed Txns : " << m.completed_count << "\n";
                std::cout << "    Aborted Txns   : " << m.aborted_count << "\n";
                std::cout << "    Abort Rate     : " << abort_rate << " %\n";
                std::cout << "    Avg Latency    : " << m.GetAverageLatencyMs() << " ms\n";
                std::cout << "    Latency Samples: " << m.latencies_ms.size() << " samples\n";
            }
        } else {
            std::cout << "Report: No latency convergence (+-1% latency change across 3 consecutive buckets) observed in 10 buckets.\n";
            std::cout << "        The workload performance is DIVERGING.\n";
        }
        std::cout << "====================================================\n";
    }
};

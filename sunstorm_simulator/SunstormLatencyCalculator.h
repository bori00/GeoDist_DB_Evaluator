#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include "Workload.h"

/**
 * @brief Holds overall latency metrics and percentiles for a Sunstorm transaction category.
 */
struct SunstormOverallLatencyResult {
    size_t category_index{0};
    double avg_latency{0.0};
    double p25{0.0};
    double p50{0.0};
    double p75{0.0};
    double p90{0.0};
    double p99{0.0};
    double p100{0.0};
    bool is_saturated{false};
    std::vector<std::pair<double, double>> distribution; // (latency_ms, probability)
};

/**
 * @brief Calculates overall latency distributions with retry dynamics for Sunstorm.
 */
class SunstormLatencyCalculator {
public:
    /**
     * @brief Computes overall latency distribution for a single category given its success latency,
     * abort latency, and first-attempt abort rate.
     *
     * @param category_index Index of the category.
     * @param success_latency_ms Single-attempt success latency (ms).
     * @param abort_latency_ms Single-attempt abort latency (ms, equal to total_abort_latency_ms).
     * @param first_attempt_abort_rate Measured or estimated steady-state 1st-attempt abort rate in [0, 1].
     * @param is_saturated True if the workload saturated (aborts diverging).
     * @return SunstormOverallLatencyResult containing average, percentiles, and distribution.
     */
    static SunstormOverallLatencyResult CalculateCategoryLatency(
        size_t category_index,
        double success_latency_ms,
        double abort_latency_ms,
        double first_attempt_abort_rate,
        bool is_saturated = false) {

        SunstormOverallLatencyResult result;
        result.category_index = category_index;

        if (is_saturated || first_attempt_abort_rate >= 1.0 - 1e-9) {
            result.is_saturated = true;
            result.avg_latency = std::numeric_limits<double>::infinity();
            result.p25 = std::numeric_limits<double>::infinity();
            result.p50 = std::numeric_limits<double>::infinity();
            result.p75 = std::numeric_limits<double>::infinity();
            result.p90 = std::numeric_limits<double>::infinity();
            result.p99 = std::numeric_limits<double>::infinity();
            result.p100 = std::numeric_limits<double>::infinity();
            result.distribution = {
                {std::numeric_limits<double>::infinity(), 1.0}
            };
            return result;
        }

        if (first_attempt_abort_rate <= 1e-9) {
            result.is_saturated = false;
            result.avg_latency = success_latency_ms;
            result.p25 = success_latency_ms;
            result.p50 = success_latency_ms;
            result.p75 = success_latency_ms;
            result.p90 = success_latency_ms;
            result.p99 = success_latency_ms;
            result.p100 = success_latency_ms;
            result.distribution = {
                {success_latency_ms, 1.0}
            };
            return result;
        }

        double p = first_attempt_abort_rate;
        double current_reach_prob = 1.0;
        std::vector<std::pair<double, double>> mixture;
        double total_p = 0.0;
        int max_attempts = 100;

        for (int n = 1; n <= max_attempts; ++n) {
            if (current_reach_prob < 0.001 && n > 1) {
                break;
            }

            double p_attempt_success = current_reach_prob * (1.0 - p);
            double total_time = (n - 1) * abort_latency_ms + success_latency_ms;

            mixture.emplace_back(total_time, p_attempt_success);
            total_p += p_attempt_success;
            current_reach_prob *= p;
        }

        if (total_p > 0.0) {
            for (auto& entry : mixture) {
                entry.second /= total_p;
            }
        }

        std::sort(mixture.begin(), mixture.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });

        // Compute average latency
        double avg_lat = 0.0;
        for (const auto& entry : mixture) {
            avg_lat += entry.first * entry.second;
        }

        // Compute percentiles
        auto get_percentile = [&](double percentile_val) -> double {
            if (percentile_val >= 1.0) {
                return mixture.back().first;
            }
            double cum_prob = 0.0;
            for (const auto& entry : mixture) {
                cum_prob += entry.second;
                if (cum_prob >= percentile_val - 1e-9) {
                    return entry.first;
                }
            }
            return mixture.back().first;
        };

        result.is_saturated = false;
        result.avg_latency = avg_lat;
        result.p25 = get_percentile(0.25);
        result.p50 = get_percentile(0.50);
        result.p75 = get_percentile(0.75);
        result.p90 = get_percentile(0.90);
        result.p99 = get_percentile(0.99);
        result.p100 = mixture.back().first;
        result.distribution = std::move(mixture);

        return result;
    }

    /**
     * @brief Computes overall latencies for all categories in a Sunstorm workload.
     *
     * @param workload The Sunstorm workload.
     * @param first_attempt_abort_rates Vector of measured 1st-attempt abort rates per category.
     * @param is_saturated True if the workload saturated.
     * @return Vector of SunstormOverallLatencyResult per category.
     */
    static std::vector<SunstormOverallLatencyResult> CalculateWorkloadLatencies(
        const Workload& workload,
        const std::vector<double>& first_attempt_abort_rates,
        bool is_saturated = false) {

        std::vector<SunstormOverallLatencyResult> results;
        results.reserve(workload.categories.size());

        for (size_t c = 0; c < workload.categories.size(); ++c) {
            const auto& cat = workload.categories[c].first;
            double abort_latency_ms = cat.total_abort_latency_ms;
            if (abort_latency_ms <= 0.0) {
                double base = workload.read_time_ms + workload.compute_time_ms + workload.write_time_ms;
                abort_latency_ms = TxnCategory::IsMultiRegion(cat.table_data_access_patterns, workload.db.kNumRegions) ? (workload.kWRTTMs + base) : base;
            }
            // For Sunstorm, single-attempt success latency is equal to total_abort_latency_ms
            double success_latency_ms = abort_latency_ms;
            double abort_rate = (c < first_attempt_abort_rates.size()) ? first_attempt_abort_rates[c] : 0.0;

            results.push_back(CalculateCategoryLatency(
                c, success_latency_ms, abort_latency_ms, abort_rate, is_saturated));
        }

        return results;
    }

    /**
     * @brief Exports latency distributions per category to CSV (latency_results.csv).
     * @param csv_filepath Output path of the latency CSV file.
     * @param workload_name Name of the workload.
     * @param results Vector of overall latency results.
     * @return True if export succeeded; false otherwise.
     */
    static bool ExportLatenciesCsv(
        const std::string& csv_filepath,
        const std::string& workload_name,
        const std::vector<SunstormOverallLatencyResult>& results) {

        if (!csv_filepath.empty()) {
            std::filesystem::path p(csv_filepath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        }

        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latency CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }

        for (const auto& res : results) {
            file << workload_name << ","
                 << res.category_index << ",";

            if (res.is_saturated || std::isinf(res.avg_latency)) {
                file << "inf,inf,inf,inf,inf,inf,inf\n";
            } else {
                file << res.avg_latency << ","
                     << res.p25 << ","
                     << res.p50 << ","
                     << res.p75 << ","
                     << res.p90 << ","
                     << res.p99 << ","
                     << res.p100 << "\n";
            }
        }

        file.close();
        return true;
    }
};

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "DSQLTxnCategory.h"
#include "DSQLWorkload.h"

/**
 * @brief Holds calculated overall latency distribution metrics for a single transaction category.
 */
struct DSQLOverallLatencyResult {
    size_t category_index{0};
    double avg_latency{0.0};
    double p25{0.0};
    double p50{0.0};
    double p75{0.0};
    double p90{0.0};
    double p99{0.0};
    double p100{0.0};
    bool is_saturated{false};
    std::vector<std::pair<double, double>> distribution; // (value, prob) pairs
};

/**
 * @brief Computes overall latency distributions for DSQL transactions based on retry dynamics,
 * matching the analytical estimation methodology without direct empirical measurement.
 */
class DSQLLatencyCalculator {
public:
    static constexpr double kMinProbabilityThreshold = 0.001;
    static constexpr size_t kMaxAttempts = 100;

    /**
     * @brief Computes overall latency distribution for a single category given its success latency,
     * abort latency, and 1st-attempt abort rate.
     * @param category_index Index of the category.
     * @param success_latency_ms Single-attempt success latency (pre_commit_decide + post_commit).
     * @param abort_latency_ms Single-attempt abort latency (pre_commit_decide + post_abort).
     * @param abort_rate 1st-attempt abort rate.
     * @param is_saturated Whether the category/workload is saturated (results in infinite latency).
     * @return DSQLOverallLatencyResult containing percentiles, average, and discrete distribution.
     */
    static DSQLOverallLatencyResult CalculateCategoryLatency(
        size_t category_index,
        double success_latency_ms,
        double abort_latency_ms,
        double abort_rate,
        bool is_saturated = false) {

        DSQLOverallLatencyResult result;
        result.category_index = category_index;

        if (is_saturated || abort_rate >= 0.999 || abort_rate >= 1.0) {
            double inf = std::numeric_limits<double>::infinity();
            result.avg_latency = inf;
            result.p25 = inf;
            result.p50 = inf;
            result.p75 = inf;
            result.p90 = inf;
            result.p99 = inf;
            result.p100 = inf;
            result.is_saturated = true;
            result.distribution = {{inf, 1.0}};
            return result;
        }

        if (abort_rate <= 0.0) {
            result.avg_latency = success_latency_ms;
            result.p25 = success_latency_ms;
            result.p50 = success_latency_ms;
            result.p75 = success_latency_ms;
            result.p90 = success_latency_ms;
            result.p99 = success_latency_ms;
            result.p100 = success_latency_ms;
            result.is_saturated = false;
            result.distribution = {{success_latency_ms, 1.0}};
            return result;
        }

        std::map<double, double> mixture_map;
        double prob_reach_n = 1.0;
        size_t attempt = 1;

        while (prob_reach_n >= kMinProbabilityThreshold && attempt <= kMaxAttempts) {
            double prob_success_on_n = prob_reach_n * (1.0 - abort_rate);
            double latency_n = static_cast<double>(attempt - 1) * abort_latency_ms + success_latency_ms;

            if (prob_success_on_n > 0.0) {
                mixture_map[latency_n] += prob_success_on_n;
            }

            prob_reach_n *= abort_rate;
            attempt++;
        }

        if (prob_reach_n >= kMinProbabilityThreshold) {
            mixture_map[std::numeric_limits<double>::infinity()] += prob_reach_n;
        }

        // Normalize probabilities
        double total_prob = 0.0;
        for (const auto& [val, prob] : mixture_map) {
            total_prob += prob;
        }

        if (total_prob < 1e-9) {
            double inf = std::numeric_limits<double>::infinity();
            result.avg_latency = inf;
            result.p25 = inf;
            result.p50 = inf;
            result.p75 = inf;
            result.p90 = inf;
            result.p99 = inf;
            result.p100 = inf;
            result.is_saturated = true;
            result.distribution = {{inf, 1.0}};
            return result;
        }

        std::vector<std::pair<double, double>> sorted_dist;
        sorted_dist.reserve(mixture_map.size());
        for (const auto& [val, prob] : mixture_map) {
            sorted_dist.emplace_back(val, prob / total_prob);
        }

        bool has_inf = false;
        double avg = 0.0;
        for (const auto& [val, prob] : sorted_dist) {
            if (std::isinf(val)) {
                has_inf = true;
            } else {
                avg += val * prob;
            }
        }
        if (has_inf) {
            avg = std::numeric_limits<double>::infinity();
        }

        static const std::vector<double> kPercentileBoundaries = {0.25, 0.50, 0.75, 0.90, 0.99, 1.00};
        std::unordered_map<double, double> percentiles;
        double cum_prob = 0.0;
        size_t idx = 0;
        for (double boundary : kPercentileBoundaries) {
            while (idx < sorted_dist.size() - 1 && cum_prob + sorted_dist[idx].second < boundary - 1e-9) {
                cum_prob += sorted_dist[idx].second;
                idx++;
            }
            percentiles[boundary] = sorted_dist[idx].first;
        }

        result.avg_latency = avg;
        result.p25 = percentiles[0.25];
        result.p50 = percentiles[0.50];
        result.p75 = percentiles[0.75];
        result.p90 = percentiles[0.90];
        result.p99 = percentiles[0.99];
        result.p100 = percentiles[1.00];
        result.is_saturated = has_inf && std::isinf(percentiles[0.50]);
        result.distribution = std::move(sorted_dist);

        return result;
    }

    /**
     * @brief Computes overall latency distributions for all categories in a DSQL workload.
     * @param workload The DSQL workload containing categories and latency parameters.
     * @param first_attempt_abort_rates Vector of 1st-attempt abort rates per category.
     * @param is_saturated Whether the workload is saturated.
     * @return Vector of DSQLOverallLatencyResult for each category.
     */
    static std::vector<DSQLOverallLatencyResult> CalculateWorkloadLatencies(
        const DSQLWorkload& workload,
        const std::vector<double>& first_attempt_abort_rates,
        bool is_saturated = false) {

        std::vector<DSQLOverallLatencyResult> results;
        results.reserve(workload.categories.size());

        for (size_t c = 0; c < workload.categories.size(); ++c) {
            const auto& cat = workload.categories[c].first;
            double success_latency_ms = cat.pre_commit_decide_latency_ms + cat.post_commit_latency_ms;
            double abort_latency_ms = cat.pre_commit_decide_latency_ms + cat.reject_latency_ms;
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
        const std::vector<DSQLOverallLatencyResult>& results) {

        if (!csv_filepath.empty()) {
            std::filesystem::path p(csv_filepath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        }

        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latencies CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }

        for (const auto& r : results) {
            file << workload_name << "," << r.category_index << ",";
            if (r.is_saturated || std::isinf(r.avg_latency)) {
                file << (std::isinf(r.avg_latency) ? "inf" : std::to_string(r.avg_latency)) << ","
                     << (std::isinf(r.p25) ? "inf" : std::to_string(r.p25)) << ","
                     << (std::isinf(r.p50) ? "inf" : std::to_string(r.p50)) << ","
                     << (std::isinf(r.p75) ? "inf" : std::to_string(r.p75)) << ","
                     << (std::isinf(r.p90) ? "inf" : std::to_string(r.p90)) << ","
                     << (std::isinf(r.p99) ? "inf" : std::to_string(r.p99)) << ","
                     << (std::isinf(r.p100) ? "inf" : std::to_string(r.p100)) << "\n";
            } else {
                file << r.avg_latency << ","
                     << r.p25 << ","
                     << r.p50 << ","
                     << r.p75 << ","
                     << r.p90 << ","
                     << r.p99 << ","
                     << r.p100 << "\n";
            }
        }

        file.close();
        return true;
    }
};

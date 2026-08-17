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
#include <utility>
#include <vector>
#include "TxnCategory.h"
#include "Workload.h"

namespace fs = std::filesystem;

/**
 * @brief Holds calculated overall latency distribution metrics for a single transaction category.
 */
struct SSIOverallLatencyResult {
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
 * @brief Computes overall latency distributions for single-region SSI transactions based on in-DB retries
 * and WAN round-trips for remote client transactions, matching the analytical model.
 */
class SSILatencyCalculator {
public:
    static constexpr double kMinProbabilityThreshold = 0.001;
    static constexpr size_t kMaxClientAttempts = 100;

    /**
     * @brief Computes overall latency distribution for a single category given in-DB success/abort latencies,
     * total regions R, max in-DB attempts M, WRTT, and 1st-attempt abort rate.
     */
    static SSIOverallLatencyResult CalculateCategoryLatency(
        size_t category_index,
        double in_db_success_latency_ms,
        double in_db_abort_latency_ms,
        double wrtt_ms,
        uint32_t num_regions,
        uint32_t max_attempts_in_db,
        double single_abort_rate,
        bool is_saturated = false) {

        SSIOverallLatencyResult result;
        result.category_index = category_index;

        if (is_saturated || single_abort_rate >= 0.999) {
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

        uint32_t R = (num_regions > 0) ? num_regions : 1;
        double p_local = 1.0 / static_cast<double>(R);
        double p_remote = 1.0 - p_local;

        // Number of attempts inside DB before sending rejection to client:
        size_t M = (max_attempts_in_db > 0) ? static_cast<size_t>(max_attempts_in_db) : 1;

        // In-DB attempts: 0, ..., M - 1 failures + 1 success
        // Latency when transaction fails all M attempts in DB:
        double abort_lat_in_db_total = static_cast<double>(M) * in_db_abort_latency_ms;
        double p_ext_abort = std::pow(single_abort_rate, static_cast<double>(M));

        std::map<double, double> mixture_map;
        double prob_reach_k = 1.0;
        size_t client_attempt = 1;

        while (prob_reach_k >= kMinProbabilityThreshold && client_attempt <= kMaxClientAttempts) {
            for (size_t m = 0; m < M; ++m) {
                double prob_m_succ = std::pow(single_abort_rate, static_cast<double>(m)) * (1.0 - single_abort_rate);
                double total_prob_case = prob_reach_k * prob_m_succ;
                if (total_prob_case <= 0.0) continue;

                double in_db_succ_lat = static_cast<double>(m) * in_db_abort_latency_ms + in_db_success_latency_ms;

                // Local client latency
                double lat_local = static_cast<double>(client_attempt - 1) * abort_lat_in_db_total + in_db_succ_lat;
                mixture_map[lat_local] += total_prob_case * p_local;

                // Remote client latency
                if (p_remote > 0.0) {
                    double lat_remote = static_cast<double>(client_attempt) * wrtt_ms +
                                        static_cast<double>(client_attempt - 1) * abort_lat_in_db_total +
                                        in_db_succ_lat;
                    mixture_map[lat_remote] += total_prob_case * p_remote;
                }
            }

            prob_reach_k *= p_ext_abort;
            client_attempt++;
        }

        if (prob_reach_k >= kMinProbabilityThreshold) {
            mixture_map[std::numeric_limits<double>::infinity()] = prob_reach_k;
        }

        return BuildResult(category_index, mixture_map);
    }

    /**
     * @brief Computes overall latency distribution for each category in a workload.
     */
    static std::vector<SSIOverallLatencyResult> CalculateWorkloadLatencies(
        const Workload& workload,
        const std::vector<double>& first_attempt_abort_rates,
        bool is_saturated = false) {

        std::vector<SSIOverallLatencyResult> results;
        results.reserve(workload.categories.size());

        for (size_t c = 0; c < workload.categories.size(); ++c) {
            const auto& cat = workload.categories[c].first;
            double in_db_succ = cat.in_db_success_latency_ms_;
            double in_db_abort = cat.in_db_abort_latency_ms_;
            double abort_rate = first_attempt_abort_rates.at(c);

            results.push_back(CalculateCategoryLatency(
                c,
                in_db_succ,
                in_db_abort,
                workload.kWRTTMs,
                workload.db.kNumRegions,
                workload.db.kMaxAttemptsInDBCount,
                abort_rate,
                is_saturated));
        }

        return results;
    }

    /**
     * @brief Exports overall latency results to a CSV file.
     */
    static bool ExportLatenciesCsv(
        const std::string& filepath,
        const std::string& workload_name,
        const std::vector<SSIOverallLatencyResult>& results) {

        fs::path p(filepath);
        if (p.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);
        }

        bool needs_header = !fs::exists(filepath) || fs::file_size(filepath) == 0;
        std::ofstream file(filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latency export file: " << filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }
        for (const auto& res : results) {
            auto format_val = [](double v) -> std::string {
                if (std::isinf(v)) {
                    return "inf";
                }
                return std::to_string(v);
            };

            file << workload_name << ","
                 << res.category_index << ","
                 << format_val(res.avg_latency) << ","
                 << format_val(res.p25) << ","
                 << format_val(res.p50) << ","
                 << format_val(res.p75) << ","
                 << format_val(res.p90) << ","
                 << format_val(res.p99) << ","
                 << format_val(res.p100) << "\n";
        }

        file.close();
        return true;
    }

private:
    static SSIOverallLatencyResult BuildResult(
        size_t category_index,
        const std::map<double, double>& mixture_map) {

        SSIOverallLatencyResult result;
        result.category_index = category_index;

        double total_prob = 0.0;
        for (const auto& [val, prob] : mixture_map) {
            total_prob += prob;
        }

        if (total_prob <= 0.0) {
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

        std::vector<std::pair<double, double>> norm_dist;
        norm_dist.reserve(mixture_map.size());
        for (const auto& [val, prob] : mixture_map) {
            norm_dist.emplace_back(val, prob / total_prob);
        }
        result.distribution = norm_dist;

        for (const auto& [val, prob] : norm_dist) {
            if (std::isinf(val)) {
                double inf = std::numeric_limits<double>::infinity();
                result.avg_latency = inf;
                result.p25 = inf;
                result.p50 = inf;
                result.p75 = inf;
                result.p90 = inf;
                result.p99 = inf;
                result.p100 = inf;
                result.is_saturated = true;
                return result;
            }
        }

        double avg = 0.0;
        for (const auto& [val, prob] : norm_dist) {
            avg += val * prob;
        }
        result.avg_latency = avg;

        auto get_percentile = [&](double p_target) -> double {
            double cumulative = 0.0;
            for (const auto& [val, prob] : norm_dist) {
                cumulative += prob;
                if (cumulative >= p_target - 1e-9) {
                    return val;
                }
            }
            return norm_dist.empty() ? 0.0 : norm_dist.back().first;
        };

        result.p25 = get_percentile(0.25);
        result.p50 = get_percentile(0.50);
        result.p75 = get_percentile(0.75);
        result.p90 = get_percentile(0.90);
        result.p99 = get_percentile(0.99);
        result.p100 = get_percentile(1.00);
        result.is_saturated = false;

        return result;
    }
};

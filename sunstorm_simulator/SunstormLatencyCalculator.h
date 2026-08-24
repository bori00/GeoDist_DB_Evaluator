#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "Workload.h"
#include "sim_core/latency/LatencyCalculator.h"

// The retry-latency model is shared with DSQL and SSI; see
// sim_core/latency/LatencyCalculator.h. Only Sunstorm's workload mapping lives here.
using SunstormOverallLatencyResult = sim_core::OverallLatencyResult;

/**
 * @brief Maps a Sunstorm workload onto the shared retry-latency model.
 */
class SunstormLatencyCalculator {
public:
    /**
     * @brief Computes the overall latency distribution for a single category.
     * @param category_index Index of the category.
     * @param success_latency_ms Single-attempt success latency (ms).
     * @param abort_latency_ms Single-attempt abort latency (ms, equal to total_abort_latency_ms).
     * @param first_attempt_abort_rate Measured or estimated steady-state 1st-attempt abort rate in [0, 1].
     * @param is_saturated True if the workload saturated (aborts diverging).
     */
    static SunstormOverallLatencyResult CalculateCategoryLatency(
        size_t category_index,
        double success_latency_ms,
        double abort_latency_ms,
        double first_attempt_abort_rate,
        bool is_saturated = false) {

        // Sunstorm has no in-DB retries and no WAN round-trip per attempt, so it
        // is the M = 1, R = 1, wrtt = 0 case of the shared model.
        const sim_core::RetryLatencyParams params(
            success_latency_ms,
            abort_latency_ms,
            first_attempt_abort_rate,
            /*max_attempts_in_db=*/1,
            /*num_regions=*/1,
            /*wrtt_ms=*/0.0);

        return sim_core::LatencyCalculator::CalculateCategoryLatency(
            category_index, params, is_saturated);
    }

    /**
     * @brief Computes overall latencies for all categories in a Sunstorm workload.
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
     */
    static bool ExportLatenciesCsv(
        const std::string& csv_filepath,
        const std::string& workload_name,
        const std::vector<SunstormOverallLatencyResult>& results) {
        return sim_core::LatencyCalculator::ExportLatenciesCsv(csv_filepath, workload_name, results);
    }
};

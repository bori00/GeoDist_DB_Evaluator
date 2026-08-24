#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "DSQLTxnCategory.h"
#include "DSQLWorkload.h"
#include "sim_core/latency/LatencyCalculator.h"

// The retry-latency model is shared with SSI and Sunstorm; see
// sim_core/latency/LatencyCalculator.h. Only DSQL's workload mapping lives here.
using DSQLOverallLatencyResult = sim_core::OverallLatencyResult;

/**
 * @brief Maps a DSQL workload onto the shared retry-latency model.
 */
class DSQLLatencyCalculator {
public:
    /**
     * @brief Computes the overall latency distribution for a single category.
     * @param category_index Index of the category.
     * @param success_latency_ms Single-attempt success latency (pre_commit_decide + post_commit).
     * @param abort_latency_ms Single-attempt abort latency (pre_commit_decide + post_abort).
     * @param abort_rate 1st-attempt abort rate.
     * @param is_saturated Whether the category/workload is saturated (results in infinite latency).
     */
    static DSQLOverallLatencyResult CalculateCategoryLatency(
        size_t category_index,
        double success_latency_ms,
        double abort_latency_ms,
        double abort_rate,
        bool is_saturated = false) {

        // DSQL has no in-DB retries and no WAN round-trip per attempt, so it is
        // the M = 1, R = 1, wrtt = 0 case of the shared model.
        const sim_core::RetryLatencyParams params(
            success_latency_ms,
            abort_latency_ms,
            abort_rate,
            /*max_attempts_in_db=*/1,
            /*num_regions=*/1,
            /*wrtt_ms=*/0.0);

        return sim_core::LatencyCalculator::CalculateCategoryLatency(
            category_index, params, is_saturated);
    }

    /**
     * @brief Computes overall latency distributions for all categories in a DSQL workload.
     * @param workload The DSQL workload containing categories and latency parameters.
     * @param first_attempt_abort_rates Vector of 1st-attempt abort rates per category.
     * @param is_saturated Whether the workload is saturated.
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
            double abort_latency_ms = cat.total_abort_latency;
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
        const std::vector<DSQLOverallLatencyResult>& results) {
        return sim_core::LatencyCalculator::ExportLatenciesCsv(csv_filepath, workload_name, results);
    }
};

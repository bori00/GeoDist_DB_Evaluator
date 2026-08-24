#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "TxnCategory.h"
#include "Workload.h"
#include "sim_core/latency/LatencyCalculator.h"

// The retry-latency model is shared with DSQL and Sunstorm; see
// sim_core/latency/LatencyCalculator.h. Only SSI's workload mapping lives here.
using SSIOverallLatencyResult = sim_core::OverallLatencyResult;

/**
 * @brief Maps a single-region SSI workload onto the shared retry-latency model.
 */
class SSILatencyCalculator {
public:
    /**
     * @brief Computes the overall latency distribution for a single category.
     * @param category_index Index of the category.
     * @param in_db_success_latency_ms Latency of one successful in-DB attempt.
     * @param in_db_abort_latency_ms Latency of one aborted in-DB attempt.
     * @param wrtt_ms WAN round-trip, paid per client attempt by remote clients.
     * @param num_regions Total regions R; clients are spread uniformly over them.
     * @param max_attempts_in_db In-DB attempts M before a rejection goes to the client.
     * @param single_abort_rate Per-attempt abort rate.
     * @param is_saturated Whether the category/workload is saturated.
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

        // SSI is the general case of the shared model: in-DB retries plus a WAN
        // round-trip per client attempt for clients outside the DB's region.
        const sim_core::RetryLatencyParams params(
            in_db_success_latency_ms,
            in_db_abort_latency_ms,
            single_abort_rate,
            (max_attempts_in_db > 0) ? max_attempts_in_db : 1,
            num_regions,
            wrtt_ms);

        return sim_core::LatencyCalculator::CalculateCategoryLatency(
            category_index, params, is_saturated);
    }

    /**
     * @brief Computes overall latency distributions for each category in a workload.
     */
    static std::vector<SSIOverallLatencyResult> CalculateWorkloadLatencies(
        const Workload& workload,
        const std::vector<double>& first_attempt_abort_rates,
        bool is_saturated = false) {

        std::vector<SSIOverallLatencyResult> results;
        results.reserve(workload.categories.size());

        for (size_t c = 0; c < workload.categories.size(); ++c) {
            const auto& cat = workload.categories[c].first;

            results.push_back(CalculateCategoryLatency(
                c,
                cat.in_db_success_latency_ms_,
                cat.in_db_abort_latency_ms_,
                workload.kWRTTMs,
                workload.db.kNumRegions,
                workload.db.kMaxAttemptsInDBCount,
                first_attempt_abort_rates.at(c),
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
        return sim_core::LatencyCalculator::ExportLatenciesCsv(filepath, workload_name, results);
    }
};

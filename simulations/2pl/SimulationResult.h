#pragma once

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "Transaction.h"
#include "TxnCategory.h"
#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/TrendAnalysis.h"
#include "simulations/core/result/SimulationResult.h"

// Simulator.h uses these unqualified; keep the declarations the old
// SimulationResult.h provided.
using sim_core::DataPoint;
using sim_core::aggregate_into_time_buckets;
using sim_core::is_significantly_increasing_time_aware;

// The result model is shared with cockroach_simulation; only the TxnCategory
// type differs. See sim_core/result/SimulationResult.h.
using CategoryAnalysisResult = sim_core::CategoryAnalysisResult<TxnCategory>;

/// The shared result model, plus where RO txns' reads were served (--export-ro-read-paths).
class SimulationResult : public sim_core::SimulationResult<TxnCategory> {
public:
    using sim_core::SimulationResult<TxnCategory>::SimulationResult;

    static constexpr const char* kRoReadPathsCsvName = "ro_read_paths_results.csv";
    static constexpr const char* kRoReadPathsCsvHeader =
        "workload,txn_index,ro_txns,avg_keys_served_locally,avg_keys_served_remotely";

    /// Counts @p txn's keys by where they were served, if it is an RO txn that completed and
    /// started within the steady-state window.
    void RecordRoReadPaths(const Transaction& txn, double ref_start_ts) {
        if (!txn.IsRO() || !txn.ro_completed || !txn.end_timestamp.has_value()) return;
        if (ref_start_ts < GetTStart() || ref_start_ts > GetTEnd()) return;
        if (ro_read_paths_.empty()) ro_read_paths_.resize(GetCategoryResults().size());
        if (txn.category_index >= ro_read_paths_.size()) return;
        RoReadPaths& paths = ro_read_paths_[txn.category_index];
        ++paths.txns;
        paths.keys_local += txn.RoKeysServedLocally();
        paths.keys_remote += txn.RoKeysServedRemotely();
    }

    /// Appends one row per RO category: how many of its keys an RO txn had served in its home
    /// region (local leader or follower) vs at a remote leader, on average.
    bool ExportRoReadPathsCsv(const std::string& csv_filepath, const std::string& workload_name) const {
        bool needs_header = !std::filesystem::exists(csv_filepath) ||
                            std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open RO read paths CSV file for writing: " << csv_filepath << "\n";
            return false;
        }
        if (needs_header) file << kRoReadPathsCsvHeader << "\n";
        for (size_t c = 0; c < GetCategoryResults().size(); ++c) {
            const auto& cat_res = GetCategoryResults()[c];
            if (!cat_res.GetCategory().IsRO()) continue;
            const RoReadPaths paths = c < ro_read_paths_.size() ? ro_read_paths_[c] : RoReadPaths{};
            const double n = static_cast<double>(paths.txns);
            file << workload_name << "," << cat_res.GetCategoryIndex() << "," << paths.txns << ","
                 << (paths.txns ? paths.keys_local / n : 0.0) << ","
                 << (paths.txns ? paths.keys_remote / n : 0.0) << "\n";
        }
        return true;
    }

private:
    struct RoReadPaths {
        size_t txns{0};
        double keys_local{0.0};
        double keys_remote{0.0};
    };
    std::vector<RoReadPaths> ro_read_paths_;
};
using sim_core::kPlotBucketSizeMs;

// 2PL-only: prints latency-spec fields that exist on 2PL's TxnCategory alone,
// so it stays here rather than in sim_core.
inline void PrintSummary(const SimulationResult& r) {
    double duration_sec = (r.GetTEnd() - r.GetTStart()) / 1000.0;
    double total_throughput = (duration_sec > 0.0) ? (static_cast<double>(r.GetTotalCompletedTxns()) / duration_sec) : 0.0;
    double total_expected_throughput = r.GetArrivalRateTxnsPerSec();
    double total_completion_rate = (total_expected_throughput > 0.0) ? (total_throughput / total_expected_throughput) : 0.0;

    double sum_weights = 0.0;
    for (const auto& cat_res : r.GetCategoryResults()) {
        sum_weights += cat_res.GetWeight();
    }

    std::cout << "\n====================================================\n";
    std::cout << "               2PL SIMULATION RESULTS               \n";
    std::cout << "====================================================\n";
    std::cout << "Simulation Duration : " << r.GetTotalSimulationTimeMs() << " ms\n";
    std::cout << "Steady-State Window : [" << r.GetTStart() << ", " << r.GetTEnd() << "] ms (" << duration_sec << " s)\n";
    std::cout << "Restart Aborted Txns: " << (r.GetRestartAbortedTxns() ? "TRUE" : "FALSE") << "\n";
    std::cout << "Total Generated Txns: " << r.GetTotalGeneratedTxns() << "\n";
    std::cout << "Total Completed Txns: " << r.GetTotalCompletedTxns() << "\n";
    std::cout << "Total Aborted Txns  : " << r.GetTotalAbortedTxns() << "\n";
    std::cout << "Total In-Flight Txns: " << r.GetTotalInFlightTxns() << "\n";
    std::cout << "Total Throughput    : " << total_throughput << " txns/sec (Expected: " << total_expected_throughput << " txns/sec, Completion Rate: " << (total_completion_rate * 100.0) << "%)\n";
    std::cout << "Performance Status  : " << (r.AbortRateIsSaturated() ? "SATURATED (Abort Rate > 0.99)" : (r.IsConverged() ? "CONVERGED (Stable Latency & Abort Rate)" : "DIVERGING (Upward Latency or Abort Rate Trend)")) << "\n";

    for (size_t i = 0; i < r.GetCategoryResults().size(); ++i) {
        const auto& m = r.GetCategoryResults()[i];
        m.ComputePercentiles();
        double cat_throughput = (duration_sec > 0.0) ? (static_cast<double>(m.GetSteadyStateCompletedCount()) / duration_sec) : 0.0;
        double proportion = (sum_weights > 0.0) ? (m.GetWeight() / sum_weights) : 0.0;
        double expected_cat_tp = r.GetArrivalRateTxnsPerSec() * proportion;
        double cat_comp_rate = (expected_cat_tp > 0.0) ? (cat_throughput / expected_cat_tp) : 0.0;

        std::cout << "\n--- Category #" << i << " (Weight: " << m.GetWeight() << ") ---\n";
        std::cout << "  No Locks 1 Lat Spec: " << m.GetCategory().no_locks_1_latency_ms << " ms\n";
        std::cout << "  Read Latency Spec  : " << m.GetCategory().read_only_locks_latency_ms << " ms\n";
        std::cout << "  Write Latency Spec : " << m.GetCategory().read_write_locks_latency_ms << " ms\n";
        std::cout << "  Total Txns        : " << m.GetSteadyStateTotalCount() << "\n";
        std::cout << "  Completed Txns    : " << m.GetSteadyStateCompletedCount() << "\n";
        std::cout << "  Category Throughput: " << cat_throughput << " txns/sec (Expected: " << expected_cat_tp << " txns/sec, Completion Rate: " << (cat_comp_rate * 100.0) << "%)\n";
        std::cout << "  Avg Latency       : " << (r.AbortRateIsSaturated() ? "inf" : std::to_string(m.GetAverageLatencyMs())) << " ms\n";
        std::cout << "  p25 Latency       : " << m.GetP25() << " ms\n";
        std::cout << "  p50 Latency       : " << (r.AbortRateIsSaturated() ? "inf" : std::to_string(m.GetP50())) << " ms\n";
        std::cout << "  p75 Latency       : " << m.GetP75() << " ms\n";
        std::cout << "  p90 Latency       : " << m.GetP90() << " ms\n";
        std::cout << "  p99 Latency       : " << (r.AbortRateIsSaturated() ? "inf" : std::to_string(m.GetP99())) << " ms\n";
        std::cout << "  p100 Latency      : " << m.GetP100() << " ms\n";
        std::cout << "  Latency Trend     : " << (m.IsLatencyIncreasingTrend() ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
        std::cout << "  Abort Rate Trend  : " << (m.IsAbortRateIncreasingTrend() ? "SIGNIFICANTLY INCREASING (Diverging)" : "STABLE") << "\n";
    }
    std::cout << "====================================================\n";
}

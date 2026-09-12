#pragma once

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "Transaction.h"
#include "TxnCategory.h"
#include "simulations/core/result/SimulationResult.h"
#include "simulations/core/utils/Statistics.h"

// The result model is shared with the other transaction-list simulators; only the TxnCategory
// type differs. See sim_core/result/SimulationResult.h. DSQL adds the clock stalls
// (PR_dsql_clocks.md §3) of the transactions whose latency it measures.
using CategoryAnalysisResult = sim_core::CategoryAnalysisResult<TxnCategory>;

class SimulationResult : public sim_core::SimulationResult<TxnCategory> {
public:
    using sim_core::SimulationResult<TxnCategory>::SimulationResult;

    static constexpr const char* kClockStallsCsvName = "clock_stall_results.csv";
    static constexpr const char* kClockStallsCsvHeader =
        "workload,txn_index,stall,avg,p25,p50,p75,p90,p99,p100";

    struct CategoryClockStalls {
        std::vector<double> read_stall_ms;
        std::vector<double> commit_wait_ms;
    };

    /// Keeps @p txn's stalls if it counts towards the latency: completed, and started within the
    /// steady-state window.
    void RecordClockStalls(const Transaction& txn, double ref_start_ts) {
        if (txn.is_aborted || !txn.end_timestamp.has_value()) return;
        if (ref_start_ts < GetTStart() || ref_start_ts > GetTEnd()) return;
        if (clock_stalls_.empty()) clock_stalls_.resize(GetCategoryResults().size());
        if (txn.category_index >= clock_stalls_.size()) return;
        clock_stalls_[txn.category_index].read_stall_ms.push_back(txn.read_stall_ms);
        clock_stalls_[txn.category_index].commit_wait_ms.push_back(txn.commit_wait_ms);
    }

    /// Per category; empty until a transaction was recorded.
    const std::vector<CategoryClockStalls>& GetClockStalls() const { return clock_stalls_; }

    /// Appends a read_stall and a commit_wait row per category. The statistics are those of
    /// latency_results.csv, and a run without a finite latency reports inf, as there.
    bool ExportClockStallsCsv(const std::string& csv_filepath, const std::string& workload_name) const {
        bool needs_header = !std::filesystem::exists(csv_filepath) ||
                            std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open clock stalls CSV file for writing: " << csv_filepath << "\n";
            return false;
        }
        if (needs_header) file << kClockStallsCsvHeader << "\n";

        const std::vector<double> none;
        for (size_t c = 0; c < GetCategoryResults().size(); ++c) {
            const bool has = c < clock_stalls_.size();
            WriteRow(file, workload_name, c, "read_stall", has ? clock_stalls_[c].read_stall_ms : none);
            WriteRow(file, workload_name, c, "commit_wait", has ? clock_stalls_[c].commit_wait_ms : none);
        }
        return true;
    }

private:
    void WriteRow(std::ofstream& file, const std::string& workload_name, size_t category,
                  const char* stall, std::vector<double> values) const {
        file << workload_name << "," << category << "," << stall << ",";
        if (LatencyIsUnbounded()) {
            file << "inf,inf,inf,inf,inf,inf,inf\n";
            return;
        }
        double sum = 0.0;
        for (double v : values) sum += v;
        const double avg = values.empty() ? 0.0 : sum / static_cast<double>(values.size());
        const sim_core::PercentileSet p = sim_core::ComputePercentileSet(values);
        file << avg << "," << p.p25 << "," << p.p50 << "," << p.p75 << "," << p.p90 << ","
             << p.p99 << "," << p.p100 << "\n";
    }

    std::vector<CategoryClockStalls> clock_stalls_;
};

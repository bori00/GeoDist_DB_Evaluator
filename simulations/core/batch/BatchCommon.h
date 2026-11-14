#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "simulations/core/workload/TxnStreams.h"


// Batch-evaluation helpers shared by all five simulators: workload parameter
// parsing from the filename, difficulty ordering, monotonic pruning and the
// resume/skip bookkeeping. The protocol-specific parts (which CSVs exist, how
// the workload directory is located, whether names carry the .json extension)
// are parameters rather than separate copies.

namespace sim_core {

namespace fs = std::filesystem;

/// Whether a workload is identified by "name.json" or by the bare stem.
/// 2PL, SSI and Sunstorm use the filename; Cockroach and DSQL use the stem.
enum class WorkloadNameStyle { kFilename, kStem };

/// Defined below; ParseBatchCli needs it.
inline fs::path ResolveWorkloadDir(const std::string& input_dir,
                                   const std::vector<fs::path>& search_prefixes);

/// The CSV set every transaction-list simulator (2PL, Cockroach) writes.
/// A workload counts as evaluated only when it appears in all of them.
inline const std::vector<std::string> kFamilyARequiredCsvs = {
    "latency_results.csv", "abort_results.csv", "throughput_results.csv",
    "status_results.csv", "stable_txn_counts.csv", "deadlock_results.csv"};

/// Uniform plot artifact names, shared by every simulator.
inline constexpr const char* kPlotDataSuffix = "_plot_data.csv";
inline constexpr const char* kPlotPngSuffix = "_plot.png";

/// Artifact names for the optional per-region clock sample plot.
inline constexpr const char* kClockSamplesDataSuffix = "_clock_samples.csv";
inline constexpr const char* kClockSamplesPngSuffix = "_clock_samples.png";

/// Artifact names for the optional lock waiting-queue time series.
inline constexpr const char* kWaitingQueueDataSuffix = "_waiting_queue.csv";
inline constexpr const char* kWaitingQueuePngSuffix = "_waiting_queue.png";

/// Resolved command line for a batch evaluator.
///
/// All simulators take the same shape: a workload directory, an optional
/// results directory (defaulting to the workload directory), and a plot toggle.
/// Plots always go to <results_dir>/plots.
struct BatchCliArgs {
    fs::path workload_dir;
    fs::path results_dir;
    fs::path plots_dir;
    /// Environment (clock settings) file. Mandatory for Spanner and Cockroach, which check it
    /// themselves; ParseBatchCli only records what was passed.
    fs::path environment_file;
    bool create_plots{true};
    /// Off unless --plot-clock-samples is given: the per-region clock trace is a diagnostic,
    /// not part of a normal batch run's output.
    bool plot_clock_samples{false};
    /// Off unless --export-waiting-queue-stats is given: sampling every lock queue on a 100 ms
    /// grid is a diagnostic, and its per-workload CSV is not part of a normal batch run.
    bool export_waiting_queue_stats{false};
    /// Off unless --export-ro-read-paths is given: where RO txns' reads were served, for the
    /// simulators whose results support it (2PL).
    bool export_ro_read_paths{false};
    /// Status CSV of the same workloads evaluated under an easier setting -- in practice a lower
    /// WRTT. Empty unless --lower-difficulty-status is given. See LoadSaturatedWorkloadsFromStatusCsv.
    fs::path lower_difficulty_status;
    /// Workload RNG seed, from --seed. Every generator a run draws from derives from it.
    uint32_t seed{kDefaultWorkloadSeed};
    bool valid{false};
};

/// Usage string matching ParseBatchCli, for a simulator's error path.
inline std::string BatchCliUsage(const std::string& program) {
    return "Usage: " + program +
           " <workload_directory> [results_directory]\n"
           "         --environment <file> [--results-dir <dir>] [--plot|-p] [--no-plot]\n"
           "         [--plot-clock-samples] [--export-waiting-queue-stats] [--export-ro-read-paths]\n"
           "         [--lower-difficulty-status <file>] [--seed <n>]\n"
           "\n"
           "  --seed <n>            Seed of every RNG the run draws from (default 42). Runs with\n"
           "                        different seeds should write to different results directories.\n"
           "  --results-dir <dir>   Directory for all output CSVs (plots go to <dir>/plots).\n"
           "                        Defaults to the second positional argument, else the workload\n"
           "                        directory.\n"
           "  --plot-clock-samples  Also record every clock sample the run draws and plot it per\n"
           "                        region into <dir>/plots/<workload>_clock_samples.png.\n"
           "  --export-waiting-queue-stats\n"
           "                        Also sample lock waiting-queue depth every 100 ms and write\n"
           "                        <dir>/plots/<workload>_waiting_queue.{csv,png}.\n"
           "  --export-ro-read-paths\n"
           "                        Also write <dir>/ro_read_paths_results.csv: per RO category, how\n"
           "                        many keys an RO txn had served locally vs remotely, on average\n"
           "                        (Spanner only).\n"
           "  --lower-difficulty-status <file>\n"
           "                        status_results.csv of the same workloads under an easier\n"
           "                        setting, typically a lower WRTT. Anything saturated there is\n"
           "                        pruned here without simulating: raising the round-trip time\n"
           "                        cannot make a workload easier.\n"
           "  --environment <file>  REQUIRED. JSON file holding the clock settings for the run:\n"
           "                        {\n"
           "                          \"clock_uncertainty_ms_epsilon\": [ { \"value\": 0.0, \"prob\": 1.0 } ],\n"
           "                          \"clock_error_ms_epsilon\":       [ { \"value\": 0.0, \"prob\": 1.0 } ],\n"
           "                          \"clock_max_offset_ms\": 500.0\n"
           "                        }\n";
}

/// Parses "<workload_dir> [results_dir] [--results-dir <dir>] [--environment <file>]
///         [--plot|-p] [--no-plot] [--plot-clock-samples] [--seed <n>]".
///
/// The results directory may be given positionally (second argument, kept for compatibility) or
/// by --results-dir, which wins when both are present. Plotting is on by default; --no-plot
/// disables it. An option missing its value invalidates the parse rather than silently
/// swallowing the next argument.
inline BatchCliArgs ParseBatchCli(int argc, char* argv[],
                                  const std::vector<fs::path>& search_prefixes,
                                  const std::string& default_workload_dir = "") {
    BatchCliArgs args;
    std::vector<std::string> positionals;
    std::string results_dir_flag;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--plot" || arg == "-p") {
            args.create_plots = true;
        } else if (arg == "--no-plot") {
            args.create_plots = false;
        } else if (arg == "--plot-clock-samples" || arg == "--plot_clock_samples") {
            args.plot_clock_samples = true;
        } else if (arg == "--export-waiting-queue-stats" || arg == "--export_waiting_queue_stats") {
            args.export_waiting_queue_stats = true;
        } else if (arg == "--export-ro-read-paths" || arg == "--export_ro_read_paths") {
            args.export_ro_read_paths = true;
        } else if (arg == "--lower-difficulty-status" || arg == "--lower_difficulty_status") {
            if (i + 1 >= argc) return args;
            args.lower_difficulty_status = fs::path(argv[++i]);
        } else if (arg == "--results-dir" || arg == "--results_dir") {
            if (i + 1 >= argc) return args;
            results_dir_flag = argv[++i];
        } else if (arg == "--environment" || arg == "--env") {
            if (i + 1 >= argc) return args;
            args.environment_file = fs::path(argv[++i]);
        } else if (arg == "--seed") {
            if (i + 1 >= argc) return args;
            const std::string value = argv[++i];
            try {
                size_t consumed = 0;
                const unsigned long parsed = std::stoul(value, &consumed);
                if (consumed != value.size() || parsed > UINT32_MAX) return args;
                args.seed = static_cast<uint32_t>(parsed);
            } catch (const std::exception&) {
                return args;
            }
        } else if (!arg.empty() && arg[0] != '-') {
            positionals.push_back(arg);
        }
    }

    std::string raw_workload_dir = default_workload_dir;
    if (!positionals.empty()) raw_workload_dir = positionals[0];
    if (raw_workload_dir.empty()) return args;

    args.workload_dir = ResolveWorkloadDir(raw_workload_dir, search_prefixes);
    if (!fs::exists(args.workload_dir) || !fs::is_directory(args.workload_dir)) {
        return args;
    }

    if (!results_dir_flag.empty()) {
        args.results_dir = fs::path(results_dir_flag);
    } else if (positionals.size() > 1) {
        args.results_dir = fs::path(positionals[1]);
    } else {
        args.results_dir = args.workload_dir;
    }
    fs::create_directories(args.results_dir);
    args.plots_dir = args.results_dir / "plots";
    fs::create_directories(args.plots_dir);
    args.valid = true;
    return args;
}

/// Whether a file in the workload directory is a workload, as opposed to a settings file.
///
/// Two kinds of non-workload JSON live alongside workloads: config*.json, and environment files.
/// Environment files need both checks -- --environment may point at a file inside this directory
/// (caught by the equivalence check), but a directory also ships its own environment.json that a
/// run under different clock settings is not pointed at, and that one is only known by name.
inline bool IsWorkloadFile(const fs::path& path, const fs::path& environment_file) {
    if (path.extension() != ".json") return false;
    if (path.filename().string().rfind("config", 0) == 0) return false;
    if (path.filename() == "environment.json") return false;
    if (!environment_file.empty() && fs::exists(environment_file) && fs::exists(path) &&
        fs::equivalent(path, environment_file)) {
        return false;
    }
    return true;
}

/// Difficulty parameters extracted from a workload's filename (or its JSON).
struct WorkloadParams {
    std::string name;
    fs::path file_path;
    double tps{0.0};
    double mr_pct{0.0};
    uint64_t hot_keys{0};
    bool parsed_valid{false};
};

/// Reads a workload's difficulty parameters from its filename, which encodes them as
/// "<prefix>_<tps>tps_<hot>hot_<mr>MR". A name that does not match leaves parsed_valid false,
/// which excludes the workload from difficulty-based pruning but still evaluates it.
///
/// The workload JSON is deliberately not opened as a fallback: the filename is the only place
/// the multi-region percentage appears, so a JSON probe could never produce a complete set of
/// parameters anyway.
template <typename WorkloadT>
WorkloadParams ParseWorkloadParams(const fs::path& file_path, WorkloadNameStyle name_style = WorkloadNameStyle::kFilename) {
    WorkloadParams params;
    params.file_path = file_path;
    std::string stem = file_path.stem().string();
    params.name = (name_style == WorkloadNameStyle::kFilename) ? file_path.filename().string() : stem;

    size_t tps_pos = stem.find("tps_");
    size_t hot_pos = stem.find("hot_");
    size_t mr_pos = stem.rfind("MR");

    if (tps_pos != std::string::npos && hot_pos != std::string::npos && mr_pos != std::string::npos) {
        size_t prefix_pos = stem.rfind('_', tps_pos);
        if (prefix_pos != std::string::npos) {
            std::string tps_str = stem.substr(prefix_pos + 1, tps_pos - prefix_pos - 1);
            std::string hot_str = stem.substr(tps_pos + 4, hot_pos - (tps_pos + 4));
            std::string mr_str = stem.substr(hot_pos + 4, mr_pos - (hot_pos + 4));
            try {
                params.tps = std::stod(tps_str);
                params.hot_keys = std::stoull(hot_str);
                params.mr_pct = std::stod(mr_str);
                params.parsed_valid = true;
                return params;
            } catch (...) {}
        }
    }

    return params;
}

/// Orders workloads easiest-first: ascending TPS, then ascending multi-region
/// percentage, then descending hot-key count (more hot keys = less contention).
/// Evaluating in this order lets a saturated workload prune all harder ones.
inline void SortByDifficulty(std::vector<WorkloadParams>& workload_list) {
    std::sort(workload_list.begin(), workload_list.end(),
        [](const WorkloadParams& a, const WorkloadParams& b) {
            if (a.tps != b.tps) return a.tps < b.tps;
            if (a.mr_pct != b.mr_pct) return a.mr_pct < b.mr_pct;
            return a.hot_keys > b.hot_keys;
        });
}

/// True when `candidate` is at least as contended as `failed` in every
/// dimension, i.e. it cannot do better and can be pruned.
inline bool IsEqualOrWorse(const WorkloadParams& candidate, const WorkloadParams& failed) {
    if (!candidate.parsed_valid || !failed.parsed_valid) return false;
    return (candidate.tps >= failed.tps &&
            candidate.mr_pct >= failed.mr_pct &&
            candidate.hot_keys <= failed.hot_keys);
}

void FilterCSVToValidWorkloads(const fs::path& csv_path, const std::set<std::string>& valid_workloads, const std::string& header) {
    if (!fs::exists(csv_path)) {
        std::ofstream file(csv_path);
        file << header << "\n";
        return;
    }

    std::ifstream file(csv_path);
    if (!file.is_open()) return;

    std::vector<std::string> kept_lines;
    std::string line;
    bool is_header = true;

    while (std::getline(file, line)) {
        if (line.empty()) continue;
        if (is_header) {
            is_header = false;
            kept_lines.push_back(line);
            continue;
        }
        std::stringstream ss(line);
        std::string workload_name;
        if (std::getline(ss, workload_name, ',')) {
            if (valid_workloads.count(workload_name) > 0) {
                kept_lines.push_back(line);
            }
        }
    }
    file.close();

    std::ofstream out_file(csv_path, std::ios::trunc);
    for (const auto& l : kept_lines) {
        out_file << l << "\n";
    }
}

inline std::set<std::string> LoadExistingEvaluatedWorkloads(
        const fs::path& dir_path, const std::vector<std::string>& required_csvs) {
    auto read_csv_workloads = [&](const fs::path& csv_path) -> std::set<std::string> {
        std::set<std::string> workloads;
        if (!fs::exists(csv_path)) return workloads;
        std::ifstream file(csv_path);
        if (!file.is_open()) return workloads;

        std::string line;
        bool is_header = true;
        while (std::getline(file, line)) {
            if (line.empty()) continue;
            if (is_header) {
                is_header = false;
                continue;
            }
            std::stringstream ss(line);
            std::string workload_name;
            if (std::getline(ss, workload_name, ',')) {
                if (!workload_name.empty()) {
                    workloads.insert(workload_name);
                }
            }
        }
        return workloads;
    };

    // A workload counts as evaluated only when it appears in every required CSV.
    // The set differs per protocol: Cockroach additionally writes deadlock_results.csv,
    // and names its stability file stability_txns_results.csv rather than stable_txn_counts.csv.
    std::vector<std::set<std::string>> present;
    present.reserve(required_csvs.size());
    for (const auto& csv : required_csvs) {
        present.push_back(read_csv_workloads(dir_path / csv));
    }

    std::set<std::string> evaluated;
    if (present.empty()) return evaluated;
    for (const auto& wl : present.front()) {
        bool in_all = true;
        for (size_t i = 1; i < present.size(); ++i) {
            if (present[i].count(wl) == 0) { in_all = false; break; }
        }
        if (in_all) {
            evaluated.insert(wl);
        }
    }

    return evaluated;
}

inline fs::path ResolveWorkloadDir(const std::string& input_dir,
                                   const std::vector<fs::path>& search_prefixes) {
    if (fs::exists(input_dir) && fs::is_directory(input_dir)) {
        return fs::canonical(input_dir);
    }
    for (const auto& prefix : search_prefixes) {
        fs::path candidate = prefix.empty() ? fs::path(input_dir) : (prefix / input_dir);
        if (fs::exists(candidate) && fs::is_directory(candidate)) {
            return fs::canonical(candidate);
        }
    }
    return fs::path(input_dir);
}

/**
 * @brief Workloads previously recorded as ABORT_SATURATED, read from the status CSV.
 *
 * The status table is the single source of truth for pruning: a workload is
 * pruned only when an easier one is known to have saturated. Reading it from
 * disk means pruning survives a restart, and it deliberately ignores other
 * outcomes -- NOT_CONVERGED means "ran out of time", not "too contended", so it
 * says nothing about harder workloads.
 *
 * @param workload_dir Directory holding the workload JSONs (may differ from the
 *        results directory).
 */
template <typename WorkloadT>
std::vector<WorkloadParams> LoadSaturatedWorkloadsFromStatusCsv(
        const fs::path& workload_dir,
        const fs::path& status_csv_path,
        WorkloadNameStyle name_style = WorkloadNameStyle::kFilename) {
    std::vector<WorkloadParams> saturated;
    if (!fs::exists(status_csv_path)) return saturated;

    std::ifstream file(status_csv_path);
    if (!file.is_open()) return saturated;

    std::string line;
    bool is_header = true;
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        if (is_header) { is_header = false; continue; }

        std::stringstream ss(line);
        std::string workload_name, status_str;
        if (!std::getline(ss, workload_name, ',')) continue;
        if (!std::getline(ss, status_str, ',')) continue;
        if (workload_name.empty() || status_str != "ABORT_SATURATED") continue;

        fs::path json_path = workload_dir / workload_name;
        if (!fs::exists(json_path)) {
            json_path = workload_dir / (workload_name + ".json");
        }
        WorkloadParams p = ParseWorkloadParams<WorkloadT>(json_path, name_style);
        if (p.parsed_valid) {
            saturated.push_back(p);
        }
    }
    return saturated;
}

/// Names the workload being simulated, so a process killed mid-run -- by the OOM killer, whose
/// SIGKILL cannot be caught -- leaves a trace the next run picks up. simulation_evals.sh relies on
/// this name.
inline constexpr const char* kRunningWorkloadFile = ".running_workload";

inline void MarkWorkloadRunning(const fs::path& results_dir, const std::string& workload) {
    std::ofstream(results_dir / kRunningWorkloadFile, std::ios::trunc) << workload << "\n";
}

inline void ClearRunningWorkload(const fs::path& results_dir) {
    std::error_code ec;
    fs::remove(results_dir / kRunningWorkloadFile, ec);
}

/// The workload a previous process was killed while simulating, empty if none. Consumes the marker.
inline std::string TakeKilledWorkload(const fs::path& results_dir) {
    std::string name;
    {
        std::ifstream in(results_dir / kRunningWorkloadFile);
        std::getline(in, name);
    }
    ClearRunningWorkload(results_dir);
    return name;
}

}  // namespace sim_core

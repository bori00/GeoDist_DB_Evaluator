#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "simulations/core/utils/PlotScript.h"
#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/batch/BatchCommon.h"
#include "simulations/core/clocks/Environment.h"

// Shared batch runner for the attempt-record simulators (SSI, Sunstorm).
// Their three main_eval_*.cpp files were near-identical: parameter parsing from
// the filename, monotonic pruning, resume-skip, CSV appending and plot
// invocation. Only the types, the output filenames and a few log strings
// differed -- those are the BatchNaming fields below.

namespace sim_core {

namespace fs = std::filesystem;

/// Per-protocol names. Sunstorm writes different filenames from SSI.
struct BatchNaming {
    std::string label;              ///< "SSI"      -- log lines
    std::string protocol;           ///< "SunStorm" -- plot_simulation.py --protocol
    std::string abort_results_csv;  ///< "abort_results.csv"
    std::string status_results_csv; ///< "status_results.csv"
    std::string latency_results_csv;///< "latency_results.csv"
    std::string plot_data_suffix;   ///< "_plot_data.csv"
    /// Whether --environment is mandatory. Neither SSI nor Sunstorm reads a clock yet.
    bool requires_environment{false};
};




inline void TryGeneratePlot(const fs::path& json_path, const fs::path& plot_csv_path, const BatchNaming& naming) {
    std::string stem = json_path.stem().string();
    fs::path plot_png_path = json_path.parent_path() / (stem + "_plot.png");
    fs::path script_path = sim_core::ResolvePlotScript(json_path.parent_path());
    if (fs::exists(script_path)) {
        std::string cmd = "\"" + sim_core::ResolvePythonExecutable(json_path.parent_path()).string()
                          + "\" \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + json_path.filename().string() + "\" --layout family_b --protocol " + naming.protocol + " > /dev/null 2>&1";
        int ret = std::system(cmd.c_str());
        (void)ret;
    }
}

template <typename WorkloadT>
void ExportPrunedResults(const WorkloadT& wl, const fs::path& json_path, const fs::path& out_abort_csv, const fs::path& out_status_csv, const fs::path& out_latency_csv, const BatchNaming& naming) {
    bool abort_needs_header = !fs::exists(out_abort_csv) || fs::file_size(out_abort_csv) == 0;
    std::ofstream abort_file(out_abort_csv, std::ios::app);
    if (abort_file.is_open()) {
        if (abort_needs_header) {
            abort_file << "workload,txn_index,attempt,abort_probability\n";
        }
        for (size_t c = 0; c < wl.categories.size(); ++c) {
            abort_file << wl.name << "," << c << ",1,1.0\n";
        }
        abort_file.close();
    }

    bool status_needs_header = !fs::exists(out_status_csv) || fs::file_size(out_status_csv) == 0;
    std::ofstream status_file(out_status_csv, std::ios::app);
    if (status_file.is_open()) {
        if (status_needs_header) {
            status_file << "workload,status\n";
        }
        status_file << wl.name << ",ABORT_SATURATED\n";
        status_file.close();
    }

    bool latency_needs_header = !fs::exists(out_latency_csv) || fs::file_size(out_latency_csv) == 0;
    std::ofstream latency_file(out_latency_csv, std::ios::app);
    if (latency_file.is_open()) {
        if (latency_needs_header) {
            latency_file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }
        for (size_t c = 0; c < wl.categories.size(); ++c) {
            latency_file << wl.name << "," << c << ",inf,inf,inf,inf,inf,inf,inf\n";
        }
        latency_file.close();
    }

    fs::path plot_csv_path = json_path.parent_path() / (json_path.stem().string() + naming.plot_data_suffix);
    std::ofstream plot_file(plot_csv_path);
    if (plot_file.is_open()) {
        plot_file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";
        for (size_t c = 0; c < wl.categories.size(); ++c) {
            plot_file << c << ",500.0,0.0,1.0,1000.0,1000.0\n";
        }
        plot_file.close();
        TryGeneratePlot(json_path, plot_csv_path, naming);
    }
}

/// @param load Callable (const fs::path&) -> WorkloadT.
template <typename WorkloadT, typename SimulatorT, typename LoadFn>
SimulationStatus ProcessSingleWorkload(const fs::path& json_path, const fs::path& out_csv_path, const BatchNaming& naming, const LoadFn& load) {
    try {
        WorkloadT wl = load(json_path);
        std::cout << std::string("Running ") + naming.label + " workload: " << wl.name
                  << " (" << wl.categories.size() << " categories)..." << std::endl;
        SimulatorT simulator(wl);
        simulator.Run();

        std::cout << "Simulation done. Status: " << SimulationStatusToString(simulator.GetStatus())
                  << ", Time: " << simulator.GetCurrentTime()
                  << " ms, Window: [" << simulator.GetTimespanStart()
                  << " ms, " << simulator.GetTimespanEnd() << " ms]." << std::endl;

        if (simulator.ExportAbortRatesCsv(out_csv_path.string())) {
            std::cout << "Exported abort rates to: " << out_csv_path << std::endl;
        }
        fs::path status_csv_path = out_csv_path.parent_path() / naming.status_results_csv;
        if (simulator.ExportStatusCsv(status_csv_path.string())) {
            std::cout << "Exported status to: " << status_csv_path << std::endl;
        }
        fs::path latency_csv_path = out_csv_path.parent_path() / naming.latency_results_csv;
        if (simulator.ExportLatenciesCsv(latency_csv_path.string())) {
            std::cout << "Exported latencies to: " << latency_csv_path << std::endl;
        }
        fs::path plot_csv_path = json_path.parent_path() / (json_path.stem().string() + naming.plot_data_suffix);
        if (simulator.ExportCsvForPlotting(plot_csv_path.string())) {
            std::cout << "Exported plot data to: " << plot_csv_path << std::endl;
            TryGeneratePlot(json_path, plot_csv_path, naming);
        }
        return simulator.GetStatus();
    } catch (const std::exception& ex) {
        std::cerr << "Error processing workload " << json_path << ": " << ex.what() << std::endl;
        return SimulationStatus::NOT_CONVERGED;
    }
}

struct ExistingStatusInfo {
    std::set<std::string> evaluated_workloads;
    std::vector<WorkloadParams> saturated_workloads;
};

template <typename WorkloadT>
ExistingStatusInfo LoadExistingStatusAndSaturated(const fs::path& input_dir, const fs::path& status_csv_path) {
    ExistingStatusInfo info;
    if (!fs::exists(status_csv_path)) return info;

    std::ifstream file(status_csv_path);
    if (!file.is_open()) return info;

    std::string line;
    bool is_header = true;
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        if (is_header) {
            is_header = false;
            continue;
        }
        std::stringstream ss(line);
        std::string workload_name, status_str;
        if (std::getline(ss, workload_name, ',') && std::getline(ss, status_str, ',')) {
            if (!workload_name.empty()) {
                info.evaluated_workloads.insert(workload_name);
                if (workload_name.size() >= 5 && workload_name.substr(workload_name.size() - 5) == ".json") {
                    info.evaluated_workloads.insert(workload_name.substr(0, workload_name.size() - 5));
                } else {
                    info.evaluated_workloads.insert(workload_name + ".json");
                }
                if (status_str == "ABORT_SATURATED") {
                    fs::path json_path = input_dir / workload_name;
                    if (!fs::exists(json_path)) {
                        json_path = input_dir / (workload_name + ".json");
                    }
                    WorkloadParams p = ParseWorkloadParams<WorkloadT>(json_path);
                    if (p.parsed_valid) {
                        info.saturated_workloads.push_back(p);
                    }
                }
            }
        }
    }
    return info;
}

inline bool IsWorkloadEvaluated(const WorkloadParams& params, const std::set<std::string>& evaluated_workloads) {
    return evaluated_workloads.count(params.name) > 0 ||
           evaluated_workloads.count(params.file_path.filename().string()) > 0 ||
           evaluated_workloads.count(params.file_path.stem().string()) > 0;
}

/**
 * @brief Where a Family B run writes its three aggregate CSVs.
 *
 * `--results-dir` used to be read as the second positional, so simulation_evals.sh -- which passes
 * it to every simulator -- had the literal string "--results-dir" taken as the output path. Its
 * parent is empty, so all three CSVs landed in the working directory instead of the evaluation's
 * own. Two runs over different workload sets then shared one status file, and because the sets use
 * identical workload filenames, the second run skipped everything as already evaluated.
 */
struct FamilyBCliArgs {
    fs::path input_path;
    fs::path out_csv;      ///< Empty unless given explicitly as the second positional.
    fs::path results_dir;  ///< Empty unless --results-dir was given.
    /// Status CSV of the same workloads under an easier setting, typically a lower WRTT.
    fs::path lower_difficulty_status;
    fs::path environment_file;  ///< Empty unless --environment was given.
    bool valid{false};
};

inline FamilyBCliArgs ParseFamilyBCli(int argc, char* argv[], const std::string& abort_results_csv) {
    FamilyBCliArgs args;
    std::vector<std::string> positionals;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--results-dir" || arg == "--results_dir") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --results-dir needs a directory.\n";
                return args;
            }
            args.results_dir = fs::path(argv[++i]);
        } else if (arg == "--lower-difficulty-status" || arg == "--lower_difficulty_status") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --lower-difficulty-status needs a file.\n";
                return args;
            }
            args.lower_difficulty_status = fs::path(argv[++i]);
        } else if (arg == "--environment" || arg == "--env") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --environment needs a file.\n";
                return args;
            }
            args.environment_file = fs::path(argv[++i]);
        } else if (!arg.empty() && arg[0] == '-') {
            // Rejected rather than ignored: a silently swallowed flag is what caused the bug this
            // parser exists to fix.
            std::cerr << "Error: unknown option '" << arg << "'\n";
            return args;
        } else {
            positionals.push_back(arg);
        }
    }
    if (positionals.empty()) return args;

    args.input_path = fs::path(positionals[0]);
    if (positionals.size() > 1) args.out_csv = fs::path(positionals[1]);
    (void)abort_results_csv;
    args.valid = true;
    return args;
}

/**
 * @param load_workload Callable (const fs::path&, const std::optional<Environment>&) -> WorkloadT.
 *                      The environment is empty when --environment was not given.
 */
template <typename WorkloadT, typename SimulatorT, typename LoadWorkloadFn>
int RunFamilyBBatch(int argc, char* argv[], const BatchNaming& naming, LoadWorkloadFn load_workload) {
    std::cout << naming.label << " Batch Evaluator Initialized." << std::endl;
    FamilyBCliArgs cli = ParseFamilyBCli(argc, argv, naming.abort_results_csv);
    if (!cli.valid) {
        std::cout << "Usage: " << argv[0]
                  << " <workload_json_path_or_dir> [output_csv_path] [--results-dir <dir>]"
                  << " [--lower-difficulty-status <file>] [--environment <file>]" << std::endl;
        return 1;
    }
    if (naming.requires_environment && cli.environment_file.empty()) {
        std::cerr << "Error: --environment <file> is required." << std::endl;
        return 1;
    }

    std::optional<Environment> environment;
    if (!cli.environment_file.empty()) {
        try {
            environment = Environment::LoadFromFile(cli.environment_file.string());
        } catch (const std::exception& ex) {
            std::cerr << "Error: " << ex.what() << std::endl;
            return 1;
        }
        std::cout << "Environment file: " << fs::absolute(cli.environment_file) << "\n"
                  << "  clock_uncertainty_ms_epsilon: "
                  << environment->clock_uncertainty_ms_epsilon.Describe() << "\n"
                  << "  clock_error_ms_epsilon: "
                  << environment->clock_error_ms_epsilon.Describe() << std::endl;
    }
    auto load = [&](const fs::path& json_path) { return load_workload(json_path, environment); };

    fs::path input_path = cli.input_path;
    if (!fs::exists(input_path)) {
        std::cerr << "Error: Input path does not exist: " << input_path << std::endl;
        return 1;
    }
    if (!cli.results_dir.empty()) {
        fs::create_directories(cli.results_dir);
    }

    /// The explicit CSV path wins, then --results-dir, then the directory the workloads live in.
    auto resolve_out_csv = [&](const fs::path& default_dir) {
        if (!cli.out_csv.empty()) return cli.out_csv;
        if (!cli.results_dir.empty()) return cli.results_dir / naming.abort_results_csv;
        return default_dir / naming.abort_results_csv;
    };

    if (fs::is_directory(input_path)) {
        fs::path out_csv = resolve_out_csv(input_path);
        fs::path out_status_csv = out_csv.parent_path() / naming.status_results_csv;
        fs::path out_latency_csv = out_csv.parent_path() / naming.latency_results_csv;

        ExistingStatusInfo existing_info = LoadExistingStatusAndSaturated<WorkloadT>(input_path, out_status_csv);
        std::set<std::string> evaluated_workloads = existing_info.evaluated_workloads;
        std::vector<WorkloadParams> saturated_workloads = existing_info.saturated_workloads;

        // Saturation carried over from an easier setting, in practice a lower WRTT: a longer round
        // trip cannot rescue a workload that already saturated at a shorter one. Only the saturated
        // rows are taken -- merging that file's evaluated set would skip everything instead.
        if (!cli.lower_difficulty_status.empty()) {
            if (!fs::exists(cli.lower_difficulty_status)) {
                std::cerr << "Error: --lower-difficulty-status file does not exist: "
                          << cli.lower_difficulty_status << std::endl;
                return 1;
            }
            ExistingStatusInfo easier =
                LoadExistingStatusAndSaturated<WorkloadT>(input_path, cli.lower_difficulty_status);
            std::cout << "Loaded " << easier.saturated_workloads.size()
                      << " saturated workload parameter(s) from "
                      << fs::absolute(cli.lower_difficulty_status) << std::endl;
            saturated_workloads.insert(saturated_workloads.end(),
                                       easier.saturated_workloads.begin(),
                                       easier.saturated_workloads.end());
        }

        if (!evaluated_workloads.empty()) {
            std::cout << "Loaded previously evaluated workload(s) ("
                      << saturated_workloads.size() << " saturated)." << std::endl;
        }

        std::vector<WorkloadParams> workload_list;
        for (const auto& entry : fs::directory_iterator(input_path)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json" &&
                IsWorkloadFile(entry.path(), cli.environment_file)) {
                workload_list.push_back(ParseWorkloadParams<WorkloadT>(entry.path()));
            }
        }

        SortByDifficulty(workload_list);

        std::cout << "Found " << workload_list.size() << " workload file(s) in " << input_path << std::endl;

        for (const auto& params : workload_list) {
            if (IsWorkloadEvaluated(params, evaluated_workloads)) {
                std::cout << "[SKIP] Workload already evaluated: " << params.name << std::endl;
                fs::path plot_csv_path = params.file_path.parent_path() / (params.file_path.stem().string() + naming.plot_data_suffix);
                fs::path plot_png_path = params.file_path.parent_path() / (params.file_path.stem().string() + "_plot.png");
                if (fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                    TryGeneratePlot(params.file_path, plot_csv_path, naming);
                }
                continue;
            }

            bool should_prune = false;
            WorkloadParams cause;
            for (const auto& sat : saturated_workloads) {
                if (IsEqualOrWorse(params, sat)) {
                    should_prune = true;
                    cause = sat;
                    break;
                }
            }

            if (should_prune) {
                std::cout << "\n[SKIP PRUNED] Workload '" << params.name
                          << "' pruned because easier workload '" << cause.name
                          << "' saturated (TPS: " << cause.tps
                          << ", MR: " << cause.mr_pct
                          << "%, HOT: " << cause.hot_keys << ")." << std::endl;
                try {
                    WorkloadT wl = load(params.file_path);
                    ExportPrunedResults<WorkloadT>(wl, params.file_path, out_csv, out_status_csv, out_latency_csv, naming);
                } catch (...) {}
                saturated_workloads.push_back(params);
                evaluated_workloads.insert(params.name);
                evaluated_workloads.insert(params.file_path.stem().string());
            } else {
                SimulationStatus status = ProcessSingleWorkload<WorkloadT, SimulatorT>(params.file_path, out_csv, naming, load);
                evaluated_workloads.insert(params.name);
                evaluated_workloads.insert(params.file_path.stem().string());
                if (status == SimulationStatus::ABORT_SATURATED) {
                    saturated_workloads.push_back(params);
                }
            }
        }
    } else {
        fs::path out_csv = resolve_out_csv(input_path.parent_path());
        fs::path out_status_csv = out_csv.parent_path() / naming.status_results_csv;

        ExistingStatusInfo existing_info = LoadExistingStatusAndSaturated<WorkloadT>(input_path.parent_path(), out_status_csv);
        WorkloadParams params = ParseWorkloadParams<WorkloadT>(input_path);

        bool is_evaluated = IsWorkloadEvaluated(params, existing_info.evaluated_workloads);
        if (!is_evaluated) {
            try {
                WorkloadT wl = load(input_path);
                if (!wl.name.empty() && (existing_info.evaluated_workloads.count(wl.name) > 0 ||
                                         existing_info.evaluated_workloads.count(wl.name + ".json") > 0)) {
                    is_evaluated = true;
                }
            } catch (...) {}
        }

        if (is_evaluated) {
            std::cout << "[SKIP] Workload status data already available: " << params.name << std::endl;
            fs::path plot_csv_path = input_path.parent_path() / (input_path.stem().string() + naming.plot_data_suffix);
            fs::path plot_png_path = input_path.parent_path() / (input_path.stem().string() + "_plot.png");
            if (fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                TryGeneratePlot(input_path, plot_csv_path, naming);
            }
        } else {
            ProcessSingleWorkload<WorkloadT, SimulatorT>(input_path, out_csv, naming, load);
        }
    }

    return 0;
}

/// For the simulators that ignore the clock (SSI, Sunstorm).
template <typename WorkloadT, typename SimulatorT>
int RunFamilyBBatch(int argc, char* argv[], const BatchNaming& naming) {
    return RunFamilyBBatch<WorkloadT, SimulatorT>(
        argc, argv, naming,
        [](const fs::path& json_path, const std::optional<Environment>&) {
            return WorkloadT::LoadFromJsonFile(json_path.string());
        });
}

}  // namespace sim_core

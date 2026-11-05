#pragma once

#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "simulations/core/batch/BatchCommon.h"
#include "simulations/core/utils/PlotScript.h"
#include "simulations/core/clocks/Environment.h"

// Shared batch runner for the transaction-list simulators (2PL, Cockroach, DSQL).
//
// They evaluate a directory of workloads easiest-first, prune harder ones once
// an easier one saturates, and export the same six aggregate CSVs plus a
// per-workload stats file and plot. DSQL adds clock_stall_results.csv. The protocol differences are the naming
// below and the workload loader -- all thread a sim_core::Environment (read from the
// --environment file) into every Workload construction, which is why the loader is a
// callable rather than a fixed call. The runner owns the whole command line: it parses,
// validates and loads the environment once, so a main() is just a naming literal and the
// one-line loader.

namespace sim_core {

/// Analytical write-lock utilisation above which a workload is declared saturated without being
/// simulated. Utilisation is offered write rate x lock hold time per key, so past 1.0 one lock
/// cannot serve the requested rate and the queue grows without bound -- there is no steady state
/// to converge to. No margin: a borderline workload otherwise runs in a retry storm until the
/// wall-clock budget stops it.
constexpr double kMaxWriteLockUtilisation = 1.0;

struct FamilyANaming {
    std::string label;              ///< "Spanner (2PL)" -- log lines
    std::string plot_title_prefix;  ///< passed to plot_simulation.py --title-prefix
    WorkloadNameStyle name_style{WorkloadNameStyle::kFilename};
    std::vector<fs::path> search_prefixes;
    std::string default_workload_dir;
    /// Whether --environment is mandatory. True for the clock-sensitive simulators (2PL, Cockroach).
    bool requires_environment{false};
    /// Y-axis label for the --plot-clock-samples plot: the two simulators sample different
    /// quantities (Spanner an uncertainty bound, Cockroach a signed error).
    std::string clock_sample_label{"Clock sample (ms)"};
    /// Output names a simulator keeps from before it joined this runner, so its tracked results
    /// stay comparable: the abort and status CSVs, the plot data suffix, and whether plots go
    /// into the results directory itself rather than its plots/ subdirectory.
    std::string abort_results_csv{"abort_results.csv"};
    std::string status_results_csv{"status_results.csv"};
    std::string plot_data_suffix{kPlotDataSuffix};
    bool plots_in_results_dir{false};
};

/**
 * @brief Runs a full batch evaluation, command line included.
 *
 * Parses and validates argv, loads the environment when the simulator requires one, and only
 * then starts evaluating. Keeping all of that here means a main() never re-parses the command
 * line -- ParseBatchCli creates the results directories as a side effect, so it should run once.
 *
 * @param load_workload Callable (const fs::path&, const Environment&, uint32_t seed) -> WorkloadT.
 */
template <typename WorkloadT, typename SimulatorT, typename LockUtilCalcT, typename LoadWorkloadFn>
int RunFamilyABatch(int argc, char* argv[], const FamilyANaming& naming, LoadWorkloadFn load_workload) {
    BatchCliArgs cli = ParseBatchCli(argc, argv, naming.search_prefixes, naming.default_workload_dir);
    if (!cli.valid) {
        std::cerr << BatchCliUsage(argv[0]);
        return 1;
    }
    if (naming.requires_environment && cli.environment_file.empty()) {
        std::cerr << "Error: --environment <file> is required.\n\n" << BatchCliUsage(argv[0]);
        return 1;
    }

    Environment environment;
    if (!cli.environment_file.empty()) {
        try {
            environment = Environment::LoadFromFile(cli.environment_file.string());
        } catch (const std::exception& ex) {
            std::cerr << "Error: " << ex.what() << "\n";
            return 1;
        }
    }

    const fs::path workload_dir = cli.workload_dir;
    const fs::path results_dir = cli.results_dir;
    const fs::path plots_dir = naming.plots_in_results_dir ? results_dir : cli.plots_dir;
    const bool create_plots = cli.create_plots;

    std::cout << naming.label << " batch evaluator\n";
    std::cout << "Target workload directory: " << fs::absolute(workload_dir) << "\n";
    std::cout << "Output results directory: " << fs::absolute(results_dir) << "\n";
    std::cout << "Seed: " << cli.seed << "\n";
    if (!cli.environment_file.empty()) {
        std::cout << "Environment file: " << fs::absolute(cli.environment_file) << "\n"
                  << "  clock_uncertainty_ms_epsilon: "
                  << environment.clock_uncertainty_ms_epsilon.Describe() << "\n"
                  << "  clock_error_ms_epsilon: "
                  << environment.clock_error_ms_epsilon.Describe() << "\n"
                  << "  clock_max_offset_ms: " << environment.clock_max_offset_ms << "\n";
    }

    const fs::path latency_csv_path = results_dir / "latency_results.csv";
    const fs::path abort_csv_path = results_dir / naming.abort_results_csv;
    const fs::path throughput_csv_path = results_dir / "throughput_results.csv";
    const fs::path status_csv_path = results_dir / naming.status_results_csv;
    const fs::path stability_txns_csv_path = results_dir / "stable_txn_counts.csv";
    const fs::path deadlock_csv_path = results_dir / "deadlock_results.csv";
    const std::vector<std::string> required_csvs = {
        latency_csv_path.filename().string(), abort_csv_path.filename().string(),
        throughput_csv_path.filename().string(), status_csv_path.filename().string(),
        stability_txns_csv_path.filename().string(), deadlock_csv_path.filename().string()};

    using ResultT = decltype(std::declval<SimulatorT&>().Run());
    // Results that also report clock stalls (DSQL) get a CSV of their own.
    constexpr bool kExportsClockStalls = requires(const ResultT& r, const std::string& s) {
        r.ExportClockStallsCsv(s, s);
    };
    // Results that can tell where RO reads were served (2PL), under --export-ro-read-paths.
    constexpr bool kExportsRoReadPaths = requires(const ResultT& r, const std::string& s) {
        r.ExportRoReadPathsCsv(s, s);
    };

    std::vector<WorkloadParams> workload_list;
    for (const auto& entry : fs::directory_iterator(workload_dir)) {
        if (!entry.is_regular_file()) continue;
        if (!IsWorkloadFile(entry.path(), cli.environment_file)) continue;
        workload_list.push_back(ParseWorkloadParams<WorkloadT>(entry.path(), naming.name_style));
    }
    SortByDifficulty(workload_list);
    std::cout << "Found " << workload_list.size() << " JSON workload file(s) in directory.\n";

    // Drop rows for workloads that either no longer exist on disk or were never
    // fully evaluated (e.g. an interrupted run left partial rows behind).
    std::set<std::string> present_workloads;
    for (const auto& wp : workload_list) present_workloads.insert(wp.name);
    std::set<std::string> evaluated = LoadExistingEvaluatedWorkloads(results_dir, required_csvs);
    std::set<std::string> keep;
    for (const auto& name : evaluated) {
        if (present_workloads.count(name) > 0) keep.insert(name);
    }
    std::cout << "Found " << keep.size() << " previously evaluated workload(s).\n";

    FilterCSVToValidWorkloads(latency_csv_path, keep, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(abort_csv_path, keep, "workload,txn_index,attempt,abort_probability");
    FilterCSVToValidWorkloads(throughput_csv_path, keep, "workload,txn_index,throughput_txn_per_sec,expected_throughput_txn_per_sec,completion_rate");
    FilterCSVToValidWorkloads(status_csv_path, keep, "workload,status");
    FilterCSVToValidWorkloads(stability_txns_csv_path, keep, "workload,txn_index,total_txns,completed_txns");
    FilterCSVToValidWorkloads(deadlock_csv_path, keep, "workload,total_aborts,deadlock_aborts,deadlock_abort_percentage");
    if constexpr (kExportsClockStalls) {
        FilterCSVToValidWorkloads(results_dir / ResultT::kClockStallsCsvName, keep,
                                  ResultT::kClockStallsCsvHeader);
    }
    if constexpr (kExportsRoReadPaths) {
        if (cli.export_ro_read_paths) {
            FilterCSVToValidWorkloads(results_dir / ResultT::kRoReadPathsCsvName, keep,
                                      ResultT::kRoReadPathsCsvHeader);
        }
    }

    std::set<std::string> existing_workloads = keep;
    // Recorded as SIMULATION_KILLED rather than retried: it would be killed again.
    const std::string killed_workload = TakeKilledWorkload(results_dir);
    if (!killed_workload.empty()) {
        std::cout << "A previous run was killed while simulating " << killed_workload << ".\n";
    }
    std::vector<WorkloadParams> saturated_workloads =
        LoadSaturatedWorkloadsFromStatusCsv<WorkloadT>(workload_dir, status_csv_path, naming.name_style);
    if (!saturated_workloads.empty()) {
        std::cout << "Loaded " << saturated_workloads.size() << " previously saturated workload parameter(s).\n";
    }

    // Saturation carried over from an easier setting, in practice a lower WRTT. A longer round trip
    // holds every lock for longer, so it cannot rescue a workload that already saturated at a
    // shorter one -- and these are the runs that take hours to confirm what is already known.
    //
    // The parameters are parsed against *this* directory: the sets share workload filenames, so the
    // names line up and the (tps, MR, hot) ordering keeps working across the two runs. Only the
    // saturated rows are read; the evaluated set is deliberately not merged, or every workload
    // would be skipped as already done.
    if (!cli.lower_difficulty_status.empty()) {
        if (!fs::exists(cli.lower_difficulty_status)) {
            std::cerr << "Error: --lower-difficulty-status file does not exist: "
                      << cli.lower_difficulty_status << "\n";
            return 1;
        }
        std::vector<WorkloadParams> easier_saturated =
            LoadSaturatedWorkloadsFromStatusCsv<WorkloadT>(workload_dir, cli.lower_difficulty_status,
                                                           naming.name_style);
        std::cout << "Loaded " << easier_saturated.size() << " saturated workload parameter(s) from "
                  << fs::absolute(cli.lower_difficulty_status) << "\n";
        saturated_workloads.insert(saturated_workloads.end(), easier_saturated.begin(),
                                   easier_saturated.end());
    }

    /// Writes the run's clock trace and plots it per region. Called only when the workload was
    /// actually simulated: a pruned one draws nothing.
    auto run_clock_sample_plot = [&](const WorkloadT& workload, const std::string& stem,
                                     const std::string& workload_key) {
        const auto& trace = workload.clock_sample_trace();
        if (!trace || trace->empty()) {
            std::cout << "[WARNING] No clock samples recorded for " << workload_key << "\n";
            return;
        }
        const fs::path csv_path = plots_dir / (stem + kClockSamplesDataSuffix);
        const fs::path png_path = plots_dir / (stem + kClockSamplesPngSuffix);
        trace->ExportCsv(csv_path);
        fs::path python_exe = ResolvePythonExecutable(workload_dir);
        fs::path script_path = ResolveClockSamplePlotScript(workload_dir);
        std::string cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \""
                        + csv_path.string() + "\" \"" + png_path.string() + "\" \""
                        + workload_key + "\" --value-label \"" + naming.clock_sample_label + "\"";
        if (std::system(cmd.c_str()) != 0) {
            std::cerr << "[WARNING] Clock sample plot generation failed for " << workload_key << "\n";
        }
    };

    /// Writes the waiting-queue time series and plots one line per metric. Called only for a
    /// workload that was actually simulated.
    auto run_waiting_queue_plot = [&](const auto& result, const std::string& stem,
                                      const std::string& workload_key) {
        const fs::path csv_path = plots_dir / (stem + kWaitingQueueDataSuffix);
        const fs::path png_path = plots_dir / (stem + kWaitingQueuePngSuffix);
        if (!result.ExportWaitingQueueStatsCsv(csv_path.string(), workload_key)) {
            std::cout << "[WARNING] No waiting queue samples recorded for " << workload_key << "\n";
            return;
        }
        fs::path python_exe = ResolvePythonExecutable(workload_dir);
        fs::path script_path = ResolveWaitingQueuePlotScript(workload_dir);
        std::string cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \""
                        + csv_path.string() + "\" \"" + png_path.string() + "\" \""
                        + workload_key + "\" --protocol \"" + naming.label + "\"";
        if (std::system(cmd.c_str()) != 0) {
            std::cerr << "[WARNING] Waiting queue plot generation failed for " << workload_key << "\n";
        }
    };

    auto run_plot = [&](const fs::path& plot_csv_path, const fs::path& plot_png_path,
                        const std::string& workload_key) {
        fs::path python_exe = ResolvePythonExecutable(workload_dir);
        fs::path script_path = ResolvePlotScript(workload_dir);
        std::string cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \""
                        + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \""
                        + workload_key + "\" --layout family_a --title-prefix \""
                        + naming.plot_title_prefix + "\"";
        if (std::system(cmd.c_str()) != 0) {
            std::cerr << "[WARNING] Plot generation failed for " << workload_key << "\n";
        }
    };

    for (const auto& params : workload_list) {
        const std::string workload_key = params.name;
        const std::string stem = params.file_path.stem().string();
        const fs::path plot_csv_path = plots_dir / (stem + naming.plot_data_suffix);
        const fs::path plot_png_path = plots_dir / (stem + kPlotPngSuffix);

        // Already-evaluated workloads are left alone even when they would be
        // pruned: their rows are recorded, and re-pruning would duplicate them.
        if (existing_workloads.count(workload_key) > 0) {
            std::cout << "[SKIP] Workload already evaluated: " << workload_key << "\n";
            if (create_plots && fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                run_plot(plot_csv_path, plot_png_path, workload_key);
            }
            continue;
        }
        const bool killed = workload_key == killed_workload;
        bool should_prune = killed;
        WorkloadParams pruning_cause;
        for (const auto& failed : saturated_workloads) {
            if (IsEqualOrWorse(params, failed)) {
                should_prune = true;
                pruning_cause = failed;
                break;
            }
        }

        try {
            WorkloadT workload = load_workload(params.file_path, environment, cli.seed);

            // Computed before the run, not after it: a key whose offered write rate exceeds what
            // one lock can serve has no steady state, so the simulation is skipped and the
            // workload recorded as saturated outright. The same result is exported below, so
            // this costs nothing that was not already being calculated.
            LockUtilCalcT lock_calculator(workload);
            auto lock_result = lock_calculator.Calculate();
            double max_utilisation = 0.0;
            std::string max_utilisation_where;
            for (const auto& entry : lock_result.entries) {
                if (entry.write_lock_utilisation > max_utilisation) {
                    max_utilisation = entry.write_lock_utilisation;
                    max_utilisation_where = entry.table_name + " region " + std::to_string(entry.region_id);
                }
            }
            const bool over_lock_capacity = max_utilisation > kMaxWriteLockUtilisation;
            if (over_lock_capacity) {
                should_prune = true;
            }

            // Enabled before the simulator is constructed: it takes the workload by value and the
            // copy shares the log. A pruned workload never runs, so tracing it would record nothing.
            if (cli.plot_clock_samples && !should_prune) {
                workload.EnableClockSampleTrace();
            }

            if (killed) {
                std::cout << "\n[SKIP KILLED] Workload '" << workload_key
                          << "' killed a previous run (e.g. out of memory); recorded as SIMULATION_KILLED.\n";
            } else if (over_lock_capacity) {
                std::cout << "\n[SKIP OVERSUBSCRIBED] Workload '" << workload_key
                          << "' not simulated: write-lock utilisation " << max_utilisation
                          << " on " << max_utilisation_where
                          << " exceeds " << kMaxWriteLockUtilisation << ".\n";
            } else if (should_prune) {
                std::cout << "\n[SKIP PRUNED] Workload '" << workload_key
                          << "' pruned because easier workload '" << pruning_cause.name
                          << "' saturated (TPS: " << pruning_cause.tps
                          << ", MR: " << pruning_cause.mr_pct
                          << "%, HOT: " << pruning_cause.hot_keys << ").\n";
            } else {
                std::cout << "\n[RUN] Evaluating workload: " << workload_key << "\n";
            }

            // A pruned workload is recorded as saturated without simulating it, so it never gets
            // a simulator -- and therefore never a waiting-queue series either.
            auto run_simulation = [&]() {
                SimulatorT simulator(workload);
                // Set before Run(), which is why the simulator is a named local rather than a
                // temporary: the flag has to be in place before the first event is processed.
                if (cli.export_waiting_queue_stats) {
                    simulator.EnableWaitingQueueSampling();
                }
                MarkWorkloadRunning(results_dir, workload_key);
                auto result = simulator.Run();
                ClearRunningWorkload(results_dir);
                return result;
            };
            // A killed workload reports what a pruned one does, under its own status.
            ResultT result = should_prune
                ? ResultT(0.0, 0, workload.restart_aborted_txns, 0.0, 0.0, workload.kTxnPerSecond,
                          workload.categories, /*abort_rate_is_saturated=*/true, /*is_converged=*/false)
                : run_simulation();
            if (killed) result.MarkSimulationKilled();

            lock_result.ExportCsv((results_dir / (stem + "_stats.csv")).string());

            result.ExportLatenciesCsv(latency_csv_path.string(), workload_key);
            result.ExportAbortRatesCsv(abort_csv_path.string(), workload_key);
            result.ExportThroughputCsv(throughput_csv_path.string(), workload_key);
            result.ExportStatusCsv(status_csv_path.string(), workload_key);
            result.ExportStabilityTxnCountsCsv(stability_txns_csv_path.string(), workload_key);
            result.ExportDeadlockAbortsCsv(deadlock_csv_path.string(), workload_key);
            if constexpr (kExportsClockStalls) {
                result.ExportClockStallsCsv((results_dir / ResultT::kClockStallsCsvName).string(),
                                            workload_key);
            }
            if constexpr (kExportsRoReadPaths) {
                if (cli.export_ro_read_paths && !should_prune) {
                    result.ExportRoReadPathsCsv((results_dir / ResultT::kRoReadPathsCsvName).string(),
                                                workload_key);
                }
            }

            if (create_plots) {
                result.ExportCsvForPlotting(plot_csv_path.string());
                run_plot(plot_csv_path, plot_png_path, workload_key);
            }
            if (cli.plot_clock_samples && !should_prune) {
                run_clock_sample_plot(workload, stem, workload_key);
            }
            if (cli.export_waiting_queue_stats && !should_prune) {
                run_waiting_queue_plot(result, stem, workload_key);
            }

            existing_workloads.insert(workload_key);

            if (killed) {
                // Not ABORT_SATURATED, so it prunes nothing -- here or when the status CSV is reloaded.
            } else if (should_prune) {
                saturated_workloads.push_back(params);
            } else if (result.IsSaturated()) {
                // Prune only on ABORT_SATURATED, matching the status table.
                // NOT_CONVERGED means the run hit its time budget, which implies
                // nothing about harder workloads.
                std::cout << "[SATURATED] Workload " << workload_key
                          << " saturated. Pruning enabled for harder workloads.\n";
                saturated_workloads.push_back(params);
            } else {
                std::cout << "[DONE] Successfully evaluated and recorded: " << workload_key << "\n";
            }
        } catch (const std::exception& ex) {
            ClearRunningWorkload(results_dir);
            std::cerr << "[ERROR] Failed to run workload " << workload_key << ": " << ex.what() << "\n";
        }
    }

    std::cout << "\nBatch evaluation completed.\n";
    return 0;
}

}  // namespace sim_core

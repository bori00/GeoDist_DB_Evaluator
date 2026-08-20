#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "SimulationResult.h"
#include "Simulator.h"
#include "sim_core/utils/PlotScript.h"
#include "Workload.h"
#include "LockUtilisationCalculator.h"

namespace fs = std::filesystem;

struct WorkloadParams {
    std::string name;
    fs::path file_path;
    double tps{0.0};
    double mr_pct{0.0};
    uint64_t hot_keys{0};
    bool parsed_valid{false};
};

WorkloadParams ParseWorkloadParams(const fs::path& file_path) {
    WorkloadParams params;
    params.file_path = file_path;
    std::string stem = file_path.stem().string();
    params.name = stem;

    // Pattern format: simple_workload_<tps>tps_<hot>hot_<mr>MR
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

    try {
        Workload wl = Workload::LoadFromJsonFile(file_path.string());
        params.tps = wl.kTxnPerSecond;
        if (wl.db.kTables.count("Hot") > 0) {
            params.hot_keys = wl.db.kTables.at("Hot").kNumKeysPerRegion * wl.db.kNumRegions;
        }
        params.parsed_valid = true;
    } catch (...) {}

    return params;
}

bool IsEqualOrWorse(const WorkloadParams& candidate, const WorkloadParams& failed) {
    if (!candidate.parsed_valid || !failed.parsed_valid) return false;
    return (candidate.tps >= failed.tps &&
            candidate.mr_pct >= failed.mr_pct &&
            candidate.hot_keys <= failed.hot_keys);
}

std::set<std::string> LoadExistingEvaluatedWorkloads(const fs::path& dir_path) {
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

    std::set<std::string> lat_workloads = read_csv_workloads(dir_path / "latency_results.csv");
    std::set<std::string> abort_workloads = read_csv_workloads(dir_path / "abort_results.csv");
    std::set<std::string> tp_workloads = read_csv_workloads(dir_path / "throughput_results.csv");
    std::set<std::string> status_workloads = read_csv_workloads(dir_path / "status_results.csv");
    std::set<std::string> stab_txn_workloads = read_csv_workloads(dir_path / "stability_txns_results.csv");
    std::set<std::string> deadlock_workloads = read_csv_workloads(dir_path / "deadlock_results.csv");

    std::set<std::string> evaluated;
    for (const auto& wl : lat_workloads) {
        if (abort_workloads.count(wl) > 0 && tp_workloads.count(wl) > 0 && status_workloads.count(wl) > 0 && stab_txn_workloads.count(wl) > 0 && deadlock_workloads.count(wl) > 0) {
            evaluated.insert(wl);
        }
    }

    return evaluated;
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

fs::path ResolveWorkloadDir(const std::string& input_dir) {
    if (fs::exists(input_dir) && fs::is_directory(input_dir)) {
        return fs::canonical(input_dir);
    }
    fs::path p1 = fs::path("cockroach_simulation") / input_dir;
    if (fs::exists(p1) && fs::is_directory(p1)) {
        return fs::canonical(p1);
    }
    fs::path p2 = fs::path("..") / input_dir;
    if (fs::exists(p2) && fs::is_directory(p2)) {
        return fs::canonical(p2);
    }
    return fs::path(input_dir);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <workload_directory> [results_directory]\n";
        return 1;
    }

    std::string input_dir_arg = argv[1];
    fs::path workload_dir = ResolveWorkloadDir(input_dir_arg);
    if (!fs::exists(workload_dir) || !fs::is_directory(workload_dir)) {
        std::cerr << "Error: Workload directory does not exist: " << workload_dir << "\n";
        return 1;
    }

    fs::path results_dir;
    if (argc >= 3) {
        results_dir = argv[2];
    } else {
        results_dir = workload_dir;
    }

    fs::create_directories(results_dir);
    fs::path plots_dir = results_dir / "plots";
    fs::create_directories(plots_dir);

    std::cout << "Loading workloads from: " << fs::absolute(workload_dir) << "\n";
    std::cout << "Output results directory: " << fs::absolute(results_dir) << "\n";

    // Load clock error distribution from config.json in the workload folder
    fs::path config_json_path = workload_dir / "config.json";
    if (!fs::exists(config_json_path)) {
        throw std::runtime_error("Error: config.json file not found in workload directory: " + workload_dir.string());
    }
    std::vector<ClockErrorPattern> folder_clock_errors = Workload::LoadClockErrorDistributionFromConfigFile(config_json_path.string());
    std::cout << "Loaded clock error distribution from config.json\n";

    std::set<std::string> existing_workloads = LoadExistingEvaluatedWorkloads(results_dir);

    std::vector<WorkloadParams> workload_list;
    for (const auto& entry : fs::directory_iterator(workload_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            std::string filename = entry.path().filename().string();
            if (filename.rfind("config", 0) == 0) {
                continue; // Skip config.json files from being treated as workload files
            }
            workload_list.push_back(ParseWorkloadParams(entry.path()));
        }
    }

    // Sort workloads from easiest to hardest:
    // 1. Ascending TPS
    // 2. Ascending MR percentage
    // 3. Descending HOT keys count
    std::sort(workload_list.begin(), workload_list.end(),
        [](const WorkloadParams& a, const WorkloadParams& b) {
            if (a.tps != b.tps) return a.tps < b.tps;
            if (a.mr_pct != b.mr_pct) return a.mr_pct < b.mr_pct;
            return a.hot_keys > b.hot_keys;
        });

    std::set<std::string> valid_workload_names;
    for (const auto& wp : workload_list) {
        valid_workload_names.insert(wp.name);
    }

    FilterCSVToValidWorkloads(results_dir / "latency_results.csv", valid_workload_names, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(results_dir / "abort_results.csv", valid_workload_names, "workload,txn_index,attempt,abort_probability");
    FilterCSVToValidWorkloads(results_dir / "throughput_results.csv", valid_workload_names, "workload,txn_index,throughput");
    FilterCSVToValidWorkloads(results_dir / "status_results.csv", valid_workload_names, "workload,status");
    FilterCSVToValidWorkloads(results_dir / "stability_txns_results.csv", valid_workload_names, "workload,txn_index,txns_in_stability_window");
    FilterCSVToValidWorkloads(results_dir / "deadlock_results.csv", valid_workload_names, "workload,total_aborts,deadlock_aborts,deadlock_abort_percentage");

    existing_workloads = LoadExistingEvaluatedWorkloads(results_dir);

    std::vector<WorkloadParams> saturated_workloads;

    for (const auto& params : workload_list) {
        std::string name = params.name;

        // Check if pruned due to any previously failed workload with equal or easier parameters
        bool should_prune = false;
        WorkloadParams pruning_cause;
        for (const auto& failed : saturated_workloads) {
            if (IsEqualOrWorse(params, failed)) {
                should_prune = true;
                pruning_cause = failed;
                break;
            }
        }

        if (should_prune) {
            std::cout << "[PRUNED] Skipping " << name << " (pruned because workload '" << pruning_cause.name
                      << "' with equal/easier parameters saturated: TPS=" << pruning_cause.tps
                      << ", MR=" << pruning_cause.mr_pct << "%, HOT=" << pruning_cause.hot_keys << ").\n";

            Workload workload = Workload::LoadFromJsonFile(params.file_path.string(), 42, folder_clock_errors);
            SimulationResult dummy_result(0.0, 0, workload.restart_aborted_txns, 0.0, 0.0, workload.kTxnPerSecond, workload.categories, true, false);

            LockUtilisationCalculator lock_calculator(workload);
            LockUtilisationResult lock_result = lock_calculator.Calculate();
            lock_result.ExportCsv((results_dir / (name + "_stats.csv")).string());

            dummy_result.ExportCsvForPlotting((plots_dir / (name + "_plot.csv")).string());
            dummy_result.ExportLatenciesCsv((results_dir / "latency_results.csv").string(), name);
            dummy_result.ExportAbortRatesCsv((results_dir / "abort_results.csv").string(), name);
            dummy_result.ExportThroughputCsv((results_dir / "throughput_results.csv").string(), name);
            dummy_result.ExportStatusCsv((results_dir / "status_results.csv").string(), name);
            dummy_result.ExportStabilityTxnsCsv((results_dir / "stability_txns_results.csv").string(), name);
            dummy_result.ExportDeadlockAbortsCsv((results_dir / "deadlock_results.csv").string(), name);
            saturated_workloads.push_back(params);
            continue;
        }

        if (existing_workloads.count(name) > 0) {
            std::cout << "[SKIP] Workload " << name << " already evaluated.\n";
            continue;
        }

        std::cout << "\n======================================================\n";
        std::cout << "Running CockroachDB evaluation for: " << name << " (rate: " << params.tps << " txns/sec, MR: " << params.mr_pct << "%, HOT: " << params.hot_keys << ")\n";
        std::cout << "======================================================\n";

        try {
            Workload workload = Workload::LoadFromJsonFile(params.file_path.string(), 42, folder_clock_errors);
            Simulator simulator(workload);

            SimulationResult result = simulator.Run();

            if (result.IsSaturated()) {
                saturated_workloads.push_back(params);
            }

            std::string plot_csv_path = (plots_dir / (name + "_plot.csv")).string();
            std::string plot_png_path = (plots_dir / (name + "_plot.png")).string();

            LockUtilisationCalculator lock_calculator(workload);
            LockUtilisationResult lock_result = lock_calculator.Calculate();
            lock_result.ExportCsv((results_dir / (name + "_stats.csv")).string());

            result.ExportCsvForPlotting(plot_csv_path);
            result.ExportLatenciesCsv((results_dir / "latency_results.csv").string(), name);
            result.ExportAbortRatesCsv((results_dir / "abort_results.csv").string(), name);
            result.ExportThroughputCsv((results_dir / "throughput_results.csv").string(), name);
            result.ExportStatusCsv((results_dir / "status_results.csv").string(), name);
            result.ExportStabilityTxnsCsv((results_dir / "stability_txns_results.csv").string(), name);
            result.ExportDeadlockAbortsCsv((results_dir / "deadlock_results.csv").string(), name);

            std::string python_cmd = "\"" + sim_core::ResolvePythonExecutable().string() + "\" \"" + sim_core::ResolvePlotScript().string() + "\" \"" + plot_csv_path + "\" \"" + plot_png_path + "\" \"" + name + "\""
                                     + " --layout family_a --title-prefix \"CockroachDB Simulation Analysis\"";
            if (std::system(python_cmd.c_str()) != 0) {
                std::cerr << "[WARNING] Plot generation failed for " << name << "\n";
            }

            std::cout << "[DONE] Evaluation complete for " << name << "\n";
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Exception running workload " << name << ": " << e.what() << "\n";
        }
    }

    std::cout << "\nBatch evaluation finished. Results saved to: " << results_dir << "\n";
    return 0;
}

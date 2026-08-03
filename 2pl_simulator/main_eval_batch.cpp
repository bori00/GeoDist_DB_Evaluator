#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "LockUtilisationCalculator.h"
#include "SimulationResult.h"
#include "Simulator.h"
#include "Workload.h"

namespace fs = std::filesystem;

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

    std::set<std::string> evaluated;
    for (const auto& wl : lat_workloads) {
        if (abort_workloads.count(wl) > 0 && tp_workloads.count(wl) > 0 && status_workloads.count(wl) > 0 && stab_txn_workloads.count(wl) > 0) {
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
    fs::path p1 = fs::path("2pl_simulator") / input_dir;
    if (fs::exists(p1) && fs::is_directory(p1)) {
        return fs::canonical(p1);
    }
    fs::path p2 = fs::path("..") / "2pl_simulator" / input_dir;
    if (fs::exists(p2) && fs::is_directory(p2)) {
        return fs::canonical(p2);
    }
    fs::path p3 = fs::path("..") / input_dir;
    if (fs::exists(p3) && fs::is_directory(p3)) {
        return fs::canonical(p3);
    }
    return input_dir;
}

fs::path ResolveScriptPath(const fs::path& dir_path, const std::string& script_name) {
    if (fs::exists(script_name)) {
        return fs::canonical(script_name);
    }
    fs::path p1 = dir_path / script_name;
    if (fs::exists(p1)) return fs::canonical(p1);

    fs::path p2 = dir_path.parent_path() / script_name;
    if (fs::exists(p2)) return fs::canonical(p2);

    fs::path p3 = fs::path("..") / "2pl_simulator" / script_name;
    if (fs::exists(p3)) return fs::canonical(p3);

    fs::path p4 = fs::path("2pl_simulator") / script_name;
    if (fs::exists(p4)) return fs::canonical(p4);

    return script_name;
}

fs::path ResolvePythonExecutable(const fs::path& dir_path) {
    const char* venv_env = std::getenv("VIRTUAL_ENV");
    if (venv_env != nullptr) {
        fs::path venv_py = fs::path(venv_env) / "bin" / "python3";
        if (fs::exists(venv_py)) return fs::absolute(venv_py);
        fs::path venv_py_plain = fs::path(venv_env) / "bin" / "python";
        if (fs::exists(venv_py_plain)) return fs::absolute(venv_py_plain);
    }

    std::vector<fs::path> candidate_venvs = {
        fs::path(".venv") / "bin" / "python3",
        fs::path("..") / ".venv" / "bin" / "python3",
        fs::path("../..") / ".venv" / "bin" / "python3",
        dir_path / ".venv" / "bin" / "python3",
        dir_path.parent_path() / ".venv" / "bin" / "python3",
        dir_path.parent_path().parent_path() / ".venv" / "bin" / "python3"
    };

    for (const auto& cand : candidate_venvs) {
        if (fs::exists(cand)) {
            return fs::absolute(cand);
        }
    }

    return "python3";
}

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
    params.name = file_path.filename().string();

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

std::vector<WorkloadParams> LoadFailedWorkloadsFromCsv(const fs::path& dir_path) {
    std::vector<WorkloadParams> failed;
    fs::path lat_csv = dir_path / "latency_results.csv";
    if (!fs::exists(lat_csv)) return failed;

    std::ifstream file(lat_csv);
    if (!file.is_open()) return failed;

    std::string line;
    bool is_header = true;
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        if (is_header) {
            is_header = false;
            continue;
        }
        std::stringstream ss(line);
        std::string workload_name, txn_idx, avg_lat;
        if (std::getline(ss, workload_name, ',') &&
            std::getline(ss, txn_idx, ',') &&
            std::getline(ss, avg_lat, ',')) {
            if (avg_lat == "inf" || avg_lat == "INF" || avg_lat == "nan") {
                fs::path json_path = dir_path / workload_name;
                WorkloadParams p = ParseWorkloadParams(json_path);
                if (p.parsed_valid) {
                    failed.push_back(p);
                }
            }
        }
    }
    return failed;
}

int main(int argc, char* argv[]) {
    bool create_plots = true;
    std::string raw_dir_path = "batch_workloads_no_retry";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--plot" || arg == "-p") {
            create_plots = true;
        } else if (arg[0] != '-') {
            raw_dir_path = arg;
        }
    }

    fs::path dir_path = ResolveWorkloadDir(raw_dir_path);

    if (!fs::exists(dir_path) || !fs::is_directory(dir_path)) {
        std::cerr << "Error: Directory path does not exist or is not a directory: " << raw_dir_path << std::endl;
        return 1;
    }

    std::cout << "Target workload directory: " << fs::absolute(dir_path) << std::endl;
    if (create_plots) {
        std::cout << "Plotting enabled (--plot flag provided)." << std::endl;
    }

    std::set<std::string> existing_workloads = LoadExistingEvaluatedWorkloads(dir_path);
    std::cout << "Found " << existing_workloads.size() << " previously evaluated workload(s)." << std::endl;

    fs::path latency_csv_path = dir_path / "latency_results.csv";
    fs::path abort_csv_path = dir_path / "abort_results.csv";
    fs::path throughput_csv_path = dir_path / "throughput_results.csv";
    fs::path status_csv_path = dir_path / "status_results.csv";
    fs::path stability_txns_csv_path = dir_path / "stable_txn_counts.csv";

    FilterCSVToValidWorkloads(latency_csv_path, existing_workloads, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(abort_csv_path, existing_workloads, "workload,txn_index,attempt,abort_probability");
    FilterCSVToValidWorkloads(throughput_csv_path, existing_workloads, "workload,txn_index,throughput_txn_per_sec,expected_throughput_txn_per_sec,completion_rate");
    FilterCSVToValidWorkloads(status_csv_path, existing_workloads, "workload,status");
    FilterCSVToValidWorkloads(stability_txns_csv_path, existing_workloads, "workload,txn_index,total_txns,completed_txns");

    std::vector<WorkloadParams> workload_list;
    for (const auto& entry : fs::directory_iterator(dir_path)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            WorkloadParams p = ParseWorkloadParams(entry.path());
            workload_list.push_back(p);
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

    std::cout << "Found " << workload_list.size() << " JSON workload file(s) in directory." << std::endl;

    std::vector<WorkloadParams> failed_workloads = LoadFailedWorkloadsFromCsv(dir_path);
    if (!failed_workloads.empty()) {
        std::cout << "Loaded " << failed_workloads.size() << " previously failed/saturated workload parameter(s)." << std::endl;
    }

    for (const auto& params : workload_list) {
        std::string workload_key = params.name;
        std::string stem = params.file_path.stem().string();

        if (existing_workloads.count(workload_key) > 0) {
            std::cout << "[SKIP] Workload already evaluated: " << workload_key << std::endl;

            if (create_plots) {
                fs::path plot_csv_path = dir_path / (stem + "_plot_data.csv");
                fs::path plot_png_path = dir_path / (stem + "_plot.png");
                if (fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                    fs::path python_exe = ResolvePythonExecutable(dir_path);
                    fs::path script_path = ResolveScriptPath(dir_path, "plot_workload.py");
                    std::string python_cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + workload_key + "\"";
                    std::system(python_cmd.c_str());
                }
            }
            continue;
        }

        // Check if pruned due to any previously failed workload with equal or easier parameters
        bool should_prune = false;
        WorkloadParams pruning_cause;
        for (const auto& failed : failed_workloads) {
            if (IsEqualOrWorse(params, failed)) {
                should_prune = true;
                pruning_cause = failed;
                break;
            }
        }

        if (should_prune) {
            std::cout << "\n[SKIP PRUNED] Workload '" << workload_key 
                      << "' pruned because workload '" << pruning_cause.name 
                      << "' with equal/easier parameters previously failed/saturated (TPS: " << pruning_cause.tps 
                      << ", MR: " << pruning_cause.mr_pct 
                      << "%, HOT: " << pruning_cause.hot_keys << ")." << std::endl;

            if (existing_workloads.count(workload_key) == 0) {
                try {
                    Workload workload = Workload::LoadFromJsonFile(params.file_path.string());
                    SimulationResult dummy_result(0.0, 0, workload.restart_aborted_txns, 0.0, 0.0, workload.kTxnPerSecond, workload.categories, true /* abort_rate_is_saturated */, false /* is_converged */);

                    std::string stem = params.file_path.stem().string();
                    fs::path stats_csv_path = dir_path / (stem + "_stats.csv");
                    LockUtilisationCalculator lock_calculator(workload);
                    LockUtilisationResult lock_result = lock_calculator.Calculate();
                    lock_result.ExportCsv(stats_csv_path.string());

                    dummy_result.ExportLatenciesCsv(latency_csv_path.string(), workload_key);
                    dummy_result.ExportAbortRatesCsv(abort_csv_path.string(), workload_key);
                    dummy_result.ExportThroughputCsv(throughput_csv_path.string(), workload_key);
                    dummy_result.ExportStatusCsv(status_csv_path.string(), workload_key);
                    dummy_result.ExportStabilityTxnCountsCsv(stability_txns_csv_path.string(), workload_key);

                    if (create_plots) {
                        fs::path plot_csv_path = dir_path / (stem + "_plot_data.csv");
                        fs::path plot_png_path = dir_path / (stem + "_plot.png");
                        dummy_result.ExportCsvForPlotting(plot_csv_path.string());

                        fs::path python_exe = ResolvePythonExecutable(dir_path);
                        fs::path script_path = ResolveScriptPath(dir_path, "plot_workload.py");
                        std::string python_cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + workload_key + "\"";
                        std::system(python_cmd.c_str());
                    }

                    existing_workloads.insert(workload_key);
                } catch (...) {}
            }
            continue;
        }

        std::cout << "\n[RUN] Evaluating workload: " << workload_key << std::endl;

        try {
            Workload workload = Workload::LoadFromJsonFile(params.file_path.string());
            Simulator simulator(workload);
            SimulationResult result = simulator.Run();

            std::string stem = params.file_path.stem().string();
            fs::path stats_csv_path = dir_path / (stem + "_stats.csv");

            LockUtilisationCalculator lock_calculator(workload);
            LockUtilisationResult lock_result = lock_calculator.Calculate();
            lock_result.ExportCsv(stats_csv_path.string());

            result.ExportLatenciesCsv(latency_csv_path.string(), workload_key);
            result.ExportAbortRatesCsv(abort_csv_path.string(), workload_key);
            result.ExportThroughputCsv(throughput_csv_path.string(), workload_key);
            result.ExportStatusCsv(status_csv_path.string(), workload_key);
            result.ExportStabilityTxnCountsCsv(stability_txns_csv_path.string(), workload_key);

            if (create_plots) {
                fs::path plot_csv_path = dir_path / (stem + "_plot_data.csv");
                fs::path plot_png_path = dir_path / (stem + "_plot.png");

                result.ExportCsvForPlotting(plot_csv_path.string());

                fs::path python_exe = ResolvePythonExecutable(dir_path);
                fs::path script_path = ResolveScriptPath(dir_path, "plot_workload.py");
                std::string python_cmd = "\"" + python_exe.string() + "\" \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + workload_key + "\"";
                int ret = std::system(python_cmd.c_str());
                if (ret != 0) {
                    std::cerr << "[WARNING] Plot generation failed for " << workload_key << std::endl;
                }
            }

            existing_workloads.insert(workload_key);

            if (result.IsSaturated() || !result.IsConverged()) {
                std::cout << "[SATURATED/FAILED] Workload " << workload_key << " saturated or failed to converge. Parameter pruning enabled for harder workloads." << std::endl;
                failed_workloads.push_back(params);
            } else {
                std::cout << "[DONE] Successfully evaluated and recorded: " << workload_key << std::endl;
            }

        } catch (const std::exception& ex) {
            std::cerr << "[ERROR] Failed to run workload " << workload_key << ": " << ex.what() << std::endl;
            failed_workloads.push_back(params);
        }
    }

    std::cout << "\nBatch evaluation completed." << std::endl;
    return 0;
}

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
        if (abort_workloads.count(wl) > 0 && abort_workloads.count(wl) > 0 && tp_workloads.count(wl) > 0 && status_workloads.count(wl) > 0 && stab_txn_workloads.count(wl) > 0) {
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

std::string ExtractBaseWorkloadName(const std::string& name) {
    size_t pos = name.rfind("_rate_");
    if (pos != std::string::npos) {
        return name.substr(0, pos);
    }
    return name;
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

    std::set<std::string> existing_workloads = LoadExistingEvaluatedWorkloads(results_dir);

    std::vector<fs::path> workload_files;
    for (const auto& entry : fs::directory_iterator(workload_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            workload_files.push_back(entry.path());
        }
    }

    std::sort(workload_files.begin(), workload_files.end());

    std::vector<std::pair<double, fs::path>> sorted_workload_files;
    for (const auto& path : workload_files) {
        try {
            Workload wl = Workload::LoadFromJsonFile(path.string());
            sorted_workload_files.push_back({wl.kTxnPerSecond, path});
        } catch (const std::exception& e) {
            std::cerr << "Warning: Could not parse " << path << ": " << e.what() << "\n";
        }
    }

    std::sort(sorted_workload_files.begin(), sorted_workload_files.end(),
              [](const auto& a, const auto& b) {
                  if (a.first != b.first) return a.first < b.first;
                  return a.second < b.second;
              });

    std::set<std::string> valid_workload_names;
    for (const auto& [rate, path] : sorted_workload_files) {
        valid_workload_names.insert(path.stem().string());
    }

    FilterCSVToValidWorkloads(results_dir / "latency_results.csv", valid_workload_names, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(results_dir / "abort_results.csv", valid_workload_names, "workload,txn_index,attempt,abort_probability");
    FilterCSVToValidWorkloads(results_dir / "throughput_results.csv", valid_workload_names, "workload,txn_index,throughput");
    FilterCSVToValidWorkloads(results_dir / "status_results.csv", valid_workload_names, "workload,status");
    FilterCSVToValidWorkloads(results_dir / "stability_txns_results.csv", valid_workload_names, "workload,txn_index,txns_in_stability_window");

    existing_workloads = LoadExistingEvaluatedWorkloads(results_dir);

    std::set<std::string> saturated_base_names;

    for (const auto& [rate, path] : sorted_workload_files) {
        std::string name = path.stem().string();
        std::string base_name = ExtractBaseWorkloadName(name);

        if (saturated_base_names.count(base_name) > 0) {
            std::cout << "[PRUNED] Skipping " << name << " (base workload " << base_name << " saturated at lower transaction rate).\n";

            Workload workload = Workload::LoadFromJsonFile(path.string());
            SimulationResult dummy_result(0.0, 0, workload.restart_aborted_txns, 0.0, 0.0, workload.kTxnPerSecond, workload.categories, true, false);

            dummy_result.ExportCsvForPlotting((plots_dir / (name + "_plot.csv")).string());
            dummy_result.ExportLatenciesCsv((results_dir / "latency_results.csv").string(), name);
            dummy_result.ExportAbortRatesCsv((results_dir / "abort_results.csv").string(), name);
            dummy_result.ExportThroughputCsv((results_dir / "throughput_results.csv").string(), name);
            dummy_result.ExportStatusCsv((results_dir / "status_results.csv").string(), name);
            dummy_result.ExportStabilityTxnsCsv((results_dir / "stability_txns_results.csv").string(), name);
            continue;
        }

        if (existing_workloads.count(name) > 0) {
            std::cout << "[SKIP] Workload " << name << " already evaluated.\n";
            continue;
        }

        std::cout << "\n======================================================\n";
        std::cout << "Running CockroachDB evaluation for: " << name << " (rate: " << rate << " txns/sec)\n";
        std::cout << "======================================================\n";

        try {
            Workload workload = Workload::LoadFromJsonFile(path.string());
            Simulator simulator(workload);

            SimulationResult result = simulator.Run();

            if (result.IsSaturated()) {
                saturated_base_names.insert(base_name);
            }

            std::string plot_csv_path = (plots_dir / (name + "_plot.csv")).string();
            std::string plot_png_path = (plots_dir / (name + "_plot.png")).string();

            result.ExportCsvForPlotting(plot_csv_path);
            result.ExportLatenciesCsv((results_dir / "latency_results.csv").string(), name);
            result.ExportAbortRatesCsv((results_dir / "abort_results.csv").string(), name);
            result.ExportThroughputCsv((results_dir / "throughput_results.csv").string(), name);
            result.ExportStatusCsv((results_dir / "status_results.csv").string(), name);
            result.ExportStabilityTxnsCsv((results_dir / "stability_txns_results.csv").string(), name);

            std::string python_cmd = "python3 cockroach_simulation/plot_workload.py \"" + plot_csv_path + "\" \"" + plot_png_path + "\" \"" + name + "\"";
            int ret = std::system(python_cmd.c_str());
            if (ret != 0) {
                // Fallback to current working directory script path
                python_cmd = "python3 plot_workload.py \"" + plot_csv_path + "\" \"" + plot_png_path + "\" \"" + name + "\"";
                std::system(python_cmd.c_str());
            }

            std::cout << "[DONE] Evaluation complete for " << name << "\n";
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Exception running workload " << name << ": " << e.what() << "\n";
        }
    }

    std::cout << "\nBatch evaluation finished. Results saved to: " << results_dir << "\n";
    return 0;
}

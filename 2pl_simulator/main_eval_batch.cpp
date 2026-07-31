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

    std::set<std::string> evaluated;
    for (const auto& wl : lat_workloads) {
        if (abort_workloads.count(wl) > 0 && tp_workloads.count(wl) > 0) {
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

    // Sanitize CSV files: remove partial entries for workloads that do not exist in all CSV files
    FilterCSVToValidWorkloads(latency_csv_path, existing_workloads, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(abort_csv_path, existing_workloads, "workload,txn_index,attempt,abort_probability");
    FilterCSVToValidWorkloads(throughput_csv_path, existing_workloads, "workload,txn_index,throughput_txn_per_sec,expected_throughput_txn_per_sec,completion_rate");

    // Discover all JSON workload files
    std::vector<fs::path> json_files;
    for (const auto& entry : fs::directory_iterator(dir_path)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            json_files.push_back(entry.path());
        }
    }

    std::sort(json_files.begin(), json_files.end());

    std::cout << "Found " << json_files.size() << " JSON workload file(s) in directory." << std::endl;

    for (const auto& file_path : json_files) {
        std::string workload_key = file_path.filename().string();

        if (existing_workloads.count(workload_key) > 0 && !create_plots) {
            std::cout << "[SKIP] Workload already evaluated: " << workload_key << std::endl;
            continue;
        }

        std::cout << "\n[RUN] Evaluating workload: " << workload_key << std::endl;

        try {
            Workload workload = Workload::LoadFromJsonFile(file_path.string());
            Simulator simulator(workload);
            SimulationResult result = simulator.Run();

            std::string stem = file_path.stem().string();
            fs::path stats_csv_path = dir_path / (stem + "_stats.csv");

            LockUtilisationCalculator lock_calculator(workload);
            LockUtilisationResult lock_result = lock_calculator.Calculate();
            lock_result.ExportCsv(stats_csv_path.string());

            result.ExportLatenciesCsv(latency_csv_path.string(), workload_key);
            result.ExportAbortRatesCsv(abort_csv_path.string(), workload_key);
            result.ExportThroughputCsv(throughput_csv_path.string(), workload_key);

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

            // Record into local memory set as well
            existing_workloads.insert(workload_key);

            std::cout << "[DONE] Successfully evaluated and recorded: " << workload_key << std::endl;

        } catch (const std::exception& ex) {
            std::cerr << "[ERROR] Failed to run workload " << workload_key << ": " << ex.what() << std::endl;
        }
    }

    std::cout << "\nBatch evaluation completed." << std::endl;
    return 0;
}

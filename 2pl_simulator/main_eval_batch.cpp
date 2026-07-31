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

    std::set<std::string> evaluated;
    for (const auto& wl : lat_workloads) {
        if (abort_workloads.count(wl) > 0) {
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

int main(int argc, char* argv[]) {
    fs::path dir_path = "../2pl_simulator/batch_workloads_with_retry";
    if (argc > 1) {
        dir_path = argv[1];
    }

    if (!fs::exists(dir_path) || !fs::is_directory(dir_path)) {
        std::cerr << "Error: Directory path does not exist or is not a directory: " << dir_path << std::endl;
        return 1;
    }

    std::cout << "Target workload directory: " << fs::absolute(dir_path) << std::endl;

    std::set<std::string> existing_workloads = LoadExistingEvaluatedWorkloads(dir_path);
    std::cout << "Found " << existing_workloads.size() << " previously evaluated workload(s)." << std::endl;

    fs::path latency_csv_path = dir_path / "latency_results.csv";
    fs::path abort_csv_path = dir_path / "abort_results.csv";

    // Sanitize CSV files: remove partial entries for workloads that do not exist in both files
    FilterCSVToValidWorkloads(latency_csv_path, existing_workloads, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");
    FilterCSVToValidWorkloads(abort_csv_path, existing_workloads, "workload,txn_index,attempt,abort_probability");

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

        if (existing_workloads.count(workload_key) > 0) {
            std::cout << "[SKIP] Workload already evaluated: " << workload_key << std::endl;
            continue;
        }

        std::cout << "\n[RUN] Evaluating workload: " << workload_key << std::endl;

        try {
            Workload workload = Workload::LoadFromJsonFile(file_path.string());
            Simulator simulator(workload);
            SimulationResult result = simulator.Run();

            std::ofstream lat_file(latency_csv_path, std::ios::app);
            std::ofstream abort_file(abort_csv_path, std::ios::app);

            for (const auto& cat_res : result.category_results) {
                cat_res.ComputePercentiles();
                lat_file << workload_key << ","
                         << cat_res.category_index << ","
                         << cat_res.GetAverageLatencyMs() << ","
                         << cat_res.p25 << ","
                         << cat_res.p50 << ","
                         << cat_res.p75 << ","
                         << cat_res.p90 << ","
                         << cat_res.p99 << ","
                         << cat_res.p100 << "\n";

                if (cat_res.attempt_stats.empty()) {
                    abort_file << workload_key << ","
                               << cat_res.category_index << ","
                               << 1 << ","
                               << 0.0 << "\n";
                } else {
                    for (const auto& [attempt_num, stat] : cat_res.attempt_stats) {
                        abort_file << workload_key << ","
                                   << cat_res.category_index << ","
                                   << attempt_num << ","
                                   << stat.GetAbortRate() << "\n";
                    }
                }
            }

            lat_file.close();
            abort_file.close();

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

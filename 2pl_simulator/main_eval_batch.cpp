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
    std::set<std::string> evaluated;

    auto read_csv = [&](const fs::path& csv_path) {
        if (!fs::exists(csv_path)) return;
        std::ifstream file(csv_path);
        if (!file.is_open()) return;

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
                    evaluated.insert(workload_name);
                }
            }
        }
    };

    read_csv(dir_path / "latency_results.csv");
    read_csv(dir_path / "abort_results.csv");

    return evaluated;
}

int main(int argc, char* argv[]) {
    fs::path dir_path = "../2pl_simulator/batch_workloads";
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

    // Ensure CSV headers exist if files are newly created
    if (!fs::exists(latency_csv_path)) {
        std::ofstream lat_file(latency_csv_path);
        lat_file << "workload,txn_index,avg_latency\n";
    }

    if (!fs::exists(abort_csv_path)) {
        std::ofstream abort_file(abort_csv_path);
        abort_file << "workload,txn_index,abort_probability\n";
    }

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
                lat_file << workload_key << ","
                         << cat_res.category_index << ","
                         << cat_res.GetAverageLatencyMs() << "\n";

                abort_file << workload_key << ","
                           << cat_res.category_index << ","
                           << cat_res.GetAbortRate() << "\n";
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

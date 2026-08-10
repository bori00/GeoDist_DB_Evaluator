#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "Simulator.h"
#include "Workload.h"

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
            params.hot_keys = static_cast<uint64_t>(wl.db.kTables.at("Hot").kNumKeysPerRegion) * wl.db.kNumRegions;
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

void TryGeneratePlot(const fs::path& json_path, const fs::path& plot_csv_path) {
    std::string stem = json_path.stem().string();
    fs::path plot_png_path = json_path.parent_path() / (stem + "_plot.png");
    fs::path script_path = json_path.parent_path() / "plot_sunstorm_simulation.py";
    if (!fs::exists(script_path)) {
        script_path = fs::path("sunstorm_simulator") / "plot_sunstorm_simulation.py";
    }
    if (fs::exists(script_path)) {
        std::string cmd = "python3 \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + json_path.filename().string() + "\" > /dev/null 2>&1";
        int ret = std::system(cmd.c_str());
        (void)ret;
    }
}

void ExportPrunedResults(const Workload& wl, const fs::path& json_path, const fs::path& out_abort_csv, const fs::path& out_status_csv) {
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

    fs::path plot_csv_path = json_path.parent_path() / (json_path.stem().string() + "_plot.csv");
    std::ofstream plot_file(plot_csv_path);
    if (plot_file.is_open()) {
        plot_file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";
        for (size_t c = 0; c < wl.categories.size(); ++c) {
            plot_file << c << ",1000.0,0.0,1.0,1000.0,1000.0\n";
        }
        plot_file.close();
        TryGeneratePlot(json_path, plot_csv_path);
    }
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cout << "Usage: " << argv[0] << " <workload_json_dir_or_file> [output_dir]" << std::endl;
        return 1;
    }

    fs::path input_path(argv[1]);
    fs::path output_dir = (argc >= 3) ? fs::path(argv[2]) : (fs::is_directory(input_path) ? input_path : input_path.parent_path());

    std::vector<fs::path> json_files;
    if (fs::is_directory(input_path)) {
        for (const auto& entry : fs::directory_iterator(input_path)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                json_files.push_back(entry.path());
            }
        }
        std::sort(json_files.begin(), json_files.end());
    } else if (fs::is_regular_file(input_path)) {
        json_files.push_back(input_path);
    } else {
        std::cerr << "Error: Input path does not exist: " << input_path << std::endl;
        return 1;
    }

    fs::create_directories(output_dir);

    fs::path out_abort_csv = output_dir / "sunstorm_simulation_abort_rates.csv";
    fs::path out_status_csv = output_dir / "sunstorm_simulation_status.csv";

    std::vector<WorkloadParams> failed_workloads;

    for (const auto& json_file : json_files) {
        WorkloadParams current_params = ParseWorkloadParams(json_file);

        bool is_pruned = false;
        for (const auto& failed_params : failed_workloads) {
            if (IsEqualOrWorse(current_params, failed_params)) {
                is_pruned = true;
                break;
            }
        }

        if (is_pruned) {
            std::cout << "[PRUNED] Skipping " << json_file.filename().string() << " (worse than known ABORT_SATURATED workload)" << std::endl;
            try {
                Workload wl = Workload::LoadFromJsonFile(json_file.string());
                ExportPrunedResults(wl, json_file, out_abort_csv, out_status_csv);
            } catch (...) {}
            continue;
        }

        std::cout << "Running SunStorm Simulation for: " << json_file.filename().string() << " ..." << std::endl;
        try {
            Workload wl = Workload::LoadFromJsonFile(json_file.string());
            Simulator sim(wl);
            sim.Run();

            sim.ExportAbortRatesCsv(out_abort_csv.string());
            sim.ExportStatusCsv(out_status_csv.string());

            fs::path plot_csv_path = json_file.parent_path() / (json_file.stem().string() + "_plot.csv");
            sim.ExportCsvForPlotting(plot_csv_path.string());
            TryGeneratePlot(json_file, plot_csv_path);

            std::cout << "  Status: " << SunstormSimulationStatusToString(sim.GetStatus())
                      << " (Simulated Time: " << sim.GetCurrentTime() << " ms)" << std::endl;

            if (sim.GetStatus() == SunstormSimulationStatus::ABORT_SATURATED) {
                if (current_params.parsed_valid) {
                    failed_workloads.push_back(current_params);
                }
            }
        } catch (const std::exception& ex) {
            std::cerr << "  Error running simulation on " << json_file.filename().string() << ": " << ex.what() << std::endl;
        }
    }

    std::cout << "\nBatch execution complete. Output CSVs written to: " << output_dir << std::endl;
    return 0;
}

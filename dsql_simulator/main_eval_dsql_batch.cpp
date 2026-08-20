#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "AdjudicatorSystem.h"
#include "DSQLSimulator.h"
#include "sim_core/utils/PlotScript.h"
#include "DSQLWorkload.h"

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
        DSQLWorkload wl = DSQLWorkload::LoadFromJsonFile(file_path.string());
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
    fs::path script_path = sim_core::ResolvePlotScript(json_path.parent_path());
    if (fs::exists(script_path)) {
        std::string cmd = "\"" + sim_core::ResolvePythonExecutable(json_path.parent_path()).string()
                          + "\" \"" + script_path.string() + "\" \"" + plot_csv_path.string() + "\" \"" + plot_png_path.string() + "\" \"" + json_path.filename().string() + "\" --layout family_b --protocol DSQL > /dev/null 2>&1";
        int ret = std::system(cmd.c_str());
        (void)ret;
    }
}

void ExportPrunedResults(const DSQLWorkload& wl, const fs::path& json_path, const fs::path& out_abort_csv, const fs::path& out_status_csv, const fs::path& out_latency_csv) {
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

    fs::path plot_csv_path = json_path.parent_path() / (json_path.stem().string() + "_plot_data.csv");
    std::ofstream plot_file(plot_csv_path);
    if (plot_file.is_open()) {
        plot_file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";
        for (size_t c = 0; c < wl.categories.size(); ++c) {
            plot_file << c << ",500.0,0.0,1.0,1000.0,1000.0\n";
        }
        plot_file.close();
        TryGeneratePlot(json_path, plot_csv_path);
    }
}

DSQLSimulationStatus ProcessSingleWorkload(const fs::path& json_path, const fs::path& out_csv_path) {
    try {
        DSQLWorkload wl = DSQLWorkload::LoadFromJsonFile(json_path.string());
        std::cout << "Running DSQL workload: " << wl.name
                  << " (" << wl.categories.size() << " categories)..." << std::endl;
        DSQLSimulator simulator(wl);
        simulator.Run();

        std::cout << "Simulation done. Status: " << DSQLSimulationStatusToString(simulator.GetStatus())
                  << ", Time: " << simulator.GetCurrentTime()
                  << " ms, Window: [" << simulator.GetTimespanStart()
                  << " ms, " << simulator.GetTimespanEnd() << " ms]." << std::endl;

        if (simulator.ExportAbortRatesCsv(out_csv_path.string())) {
            std::cout << "Exported abort rates to: " << out_csv_path << std::endl;
        }
        fs::path status_csv_path = out_csv_path.parent_path() / "status_results.csv";
        if (simulator.ExportStatusCsv(status_csv_path.string())) {
            std::cout << "Exported status to: " << status_csv_path << std::endl;
        }
        fs::path latency_csv_path = out_csv_path.parent_path() / "latency_results.csv";
        if (simulator.ExportLatenciesCsv(latency_csv_path.string())) {
            std::cout << "Exported latencies to: " << latency_csv_path << std::endl;
        }
        fs::path plot_csv_path = json_path.parent_path() / (json_path.stem().string() + "_plot_data.csv");
        if (simulator.ExportCsvForPlotting(plot_csv_path.string())) {
            std::cout << "Exported plot data to: " << plot_csv_path << std::endl;
            TryGeneratePlot(json_path, plot_csv_path);
        }
        return simulator.GetStatus();
    } catch (const std::exception& ex) {
        std::cerr << "Error processing workload " << json_path << ": " << ex.what() << std::endl;
        return DSQLSimulationStatus::NOT_CONVERGED;
    }
}

#include <set>
#include <sstream>

struct ExistingStatusInfo {
    std::set<std::string> evaluated_workloads;
    std::vector<WorkloadParams> saturated_workloads;
};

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
                    WorkloadParams p = ParseWorkloadParams(json_path);
                    if (p.parsed_valid) {
                        info.saturated_workloads.push_back(p);
                    }
                }
            }
        }
    }
    return info;
}

bool IsWorkloadEvaluated(const WorkloadParams& params, const std::set<std::string>& evaluated_workloads) {
    return evaluated_workloads.count(params.name) > 0 ||
           evaluated_workloads.count(params.file_path.filename().string()) > 0 ||
           evaluated_workloads.count(params.file_path.stem().string()) > 0;
}

int main(int argc, char* argv[]) {
    std::cout << "DSQL Batch Evaluator Initialized." << std::endl;
    if (argc <= 1) {
        std::cout << "Usage: " << argv[0] << " <workload_json_path_or_dir> [output_csv_path]" << std::endl;
        return 1;
    }

    fs::path input_path = argv[1];
    if (!fs::exists(input_path)) {
        std::cerr << "Error: Input path does not exist: " << input_path << std::endl;
        return 1;
    }

    if (fs::is_directory(input_path)) {
        fs::path out_csv = (argc > 2) ? fs::path(argv[2]) : (input_path / "abort_results.csv");
        fs::path out_status_csv = out_csv.parent_path() / "status_results.csv";
        fs::path out_latency_csv = out_csv.parent_path() / "latency_results.csv";

        ExistingStatusInfo existing_info = LoadExistingStatusAndSaturated(input_path, out_status_csv);
        std::set<std::string> evaluated_workloads = existing_info.evaluated_workloads;
        std::vector<WorkloadParams> saturated_workloads = existing_info.saturated_workloads;

        if (!evaluated_workloads.empty()) {
            std::cout << "Loaded previously evaluated workload(s) ("
                      << saturated_workloads.size() << " saturated)." << std::endl;
        }

        std::vector<WorkloadParams> workload_list;
        for (const auto& entry : fs::directory_iterator(input_path)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                workload_list.push_back(ParseWorkloadParams(entry.path()));
            }
        }

        std::sort(workload_list.begin(), workload_list.end(),
            [](const WorkloadParams& a, const WorkloadParams& b) {
                if (a.tps != b.tps) return a.tps < b.tps;
                if (a.mr_pct != b.mr_pct) return a.mr_pct < b.mr_pct;
                return a.hot_keys > b.hot_keys;
            });

        std::cout << "Found " << workload_list.size() << " workload file(s) in " << input_path << std::endl;

        for (const auto& params : workload_list) {
            if (IsWorkloadEvaluated(params, evaluated_workloads)) {
                std::cout << "[SKIP] Workload already evaluated: " << params.name << std::endl;
                fs::path plot_csv_path = params.file_path.parent_path() / (params.file_path.stem().string() + "_plot_data.csv");
                fs::path plot_png_path = params.file_path.parent_path() / (params.file_path.stem().string() + "_plot.png");
                if (fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                    TryGeneratePlot(params.file_path, plot_csv_path);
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
                    DSQLWorkload wl = DSQLWorkload::LoadFromJsonFile(params.file_path.string());
                    ExportPrunedResults(wl, params.file_path, out_csv, out_status_csv, out_latency_csv);
                } catch (...) {}
                saturated_workloads.push_back(params);
                evaluated_workloads.insert(params.name);
                evaluated_workloads.insert(params.file_path.stem().string());
            } else {
                DSQLSimulationStatus status = ProcessSingleWorkload(params.file_path, out_csv);
                evaluated_workloads.insert(params.name);
                evaluated_workloads.insert(params.file_path.stem().string());
                if (status == DSQLSimulationStatus::ABORT_SATURATED) {
                    saturated_workloads.push_back(params);
                }
            }
        }
    } else {
        fs::path out_csv = (argc > 2) ? fs::path(argv[2]) : (input_path.parent_path() / "abort_results.csv");
        fs::path out_status_csv = out_csv.parent_path() / "status_results.csv";

        ExistingStatusInfo existing_info = LoadExistingStatusAndSaturated(input_path.parent_path(), out_status_csv);
        WorkloadParams params = ParseWorkloadParams(input_path);

        bool is_evaluated = IsWorkloadEvaluated(params, existing_info.evaluated_workloads);
        if (!is_evaluated) {
            try {
                DSQLWorkload wl = DSQLWorkload::LoadFromJsonFile(input_path.string());
                if (!wl.name.empty() && (existing_info.evaluated_workloads.count(wl.name) > 0 ||
                                         existing_info.evaluated_workloads.count(wl.name + ".json") > 0)) {
                    is_evaluated = true;
                }
            } catch (...) {}
        }

        if (is_evaluated) {
            std::cout << "[SKIP] Workload status data already available: " << params.name << std::endl;
            fs::path plot_csv_path = input_path.parent_path() / (input_path.stem().string() + "_plot_data.csv");
            fs::path plot_png_path = input_path.parent_path() / (input_path.stem().string() + "_plot.png");
            if (fs::exists(plot_csv_path) && !fs::exists(plot_png_path)) {
                TryGeneratePlot(input_path, plot_csv_path);
            }
        } else {
            ProcessSingleWorkload(input_path, out_csv);
        }
    }

    return 0;
}

#include <filesystem>
#include <iostream>
#include "AdjudicatorSystem.h"
#include "DSQLSimulator.h"
#include "DSQLWorkload.h"

namespace fs = std::filesystem;

#include <vector>

void ProcessSingleWorkload(const fs::path& json_path, const fs::path& out_csv_path) {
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

    } catch (const std::exception& ex) {
        std::cerr << "Error processing workload " << json_path << ": " << ex.what() << std::endl;
    }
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
        std::vector<fs::path> json_files;
        for (const auto& entry : fs::directory_iterator(input_path)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                json_files.push_back(entry.path());
            }
        }
        std::sort(json_files.begin(), json_files.end());

        std::cout << "Found " << json_files.size() << " workload file(s) in " << input_path << std::endl;
        for (const auto& json_file : json_files) {
            ProcessSingleWorkload(json_file, out_csv);
        }
    } else {
        fs::path out_csv = (argc > 2) ? fs::path(argv[2]) : (input_path.parent_path() / "abort_results.csv");
        ProcessSingleWorkload(input_path, out_csv);
    }

    return 0;
}

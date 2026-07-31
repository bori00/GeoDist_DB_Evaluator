#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include "LockUtilisationCalculator.h"
#include "SimulationResult.h"
#include "Simulator.h"
#include "Workload.h"

int main(int argc, char* argv[]) {
    std::string json_filepath = "../2pl_simulator/sample_workload.json";
    if (argc > 1) {
        json_filepath = argv[1];
    }

    std::cout << "Loading workload from JSON file: " << json_filepath << std::endl;

    Workload workload = Workload::LoadFromJsonFile(json_filepath);

    std::cout << "Workload configuration:" << std::endl;
    std::cout << "  Txn per second: " << workload.kTxnPerSecond << std::endl;
    std::cout << "  Min simulation duration: " << workload.min_simulation_duration_ms << " ms" << std::endl;
    std::cout << "  Database regions: " << workload.db.kNumRegions << std::endl;
    std::cout << "  Database tables: " << workload.db.kTables.size() << std::endl;
    std::cout << "  Categories count: " << workload.categories.size() << std::endl;

    LockUtilisationCalculator lock_calculator(workload);
    LockUtilisationResult lock_utilisation_result = lock_calculator.Calculate();
    lock_utilisation_result.PrintSummary();

    std::string lock_csv_filepath = "2pl_lock_utilisation.csv";
    lock_utilisation_result.ExportCsv(lock_csv_filepath);

    Simulator simulator(workload);

    std::cout << "\nRunning 2PL simulation..." << std::endl;
    SimulationResult result = simulator.Run();

    result.PrintSummary();

    // Export per-category per-transaction data points to CSV and plot
    std::string csv_filepath = "2pl_simulation_results.csv";
    std::string png_filepath = "2pl_latency_plot.png";
    if (result.ExportCsvForPlotting(csv_filepath)) {
        std::cout << "\nGenerating latency plot via Python script..." << std::endl;
        std::string python_cmd = "../.venv/bin/python ../2pl_simulator/plot_simulation_results.py " + csv_filepath + " " + png_filepath;
        int ret = std::system(python_cmd.c_str());
        if (ret != 0) {
            std::string fallback_cmd = "python3 ../2pl_simulator/plot_simulation_results.py " + csv_filepath + " " + png_filepath;
            std::system(fallback_cmd.c_str());
        }
    }

    return 0;
}

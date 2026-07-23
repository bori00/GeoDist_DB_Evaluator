//
// Created by bori on 6/29/26.
//

#include <iostream>
#include <memory>
#include "BenchmarkConfig.h"
#include "LatencyBenchmark.h"
#include "BenchmarkCsvWriter.h"

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cout << "Usage: " << argv[0] << " <config_json_path> [output_latency_csv_path] [output_conflict_csv_path] [output_abort_probability_csv_path]\n";
        std::cout << "\nExample config JSON structure:\n";
        std::cout << R"({
  "workload_filepaths": [
    "workload_1.json"
  ],
  "models": [
    "DSQL",
    "SpannerNetworkingOnly",
    "SpannerWithStallTime"
  ]
})";
        return 1;
    }

    std::string config_path = argv[1];

    try {
        std::cout << "Loading benchmark configuration from: " << config_path << "\n";
        performance::BenchmarkConfig config = performance::BenchmarkConfig::ReadConfig(config_path);

        std::string output_path = (argc >= 3) ? argv[2] : config.GetLatencyOutputFilepath();
        std::string conflict_path = (argc >= 4) ? argv[3] : config.GetConflictOutputFilepath();
        std::string abort_path = (argc >= 5) ? argv[4] : config.GetAbortOutputFilepath();

        std::cout << "Running benchmark on " << config.GetWorkloads().size() << " workload(s) and " 
                  << config.GetModels().size() << " model(s)...\n";
        performance::LatencyBenchmark benchmark(config);
        
        // 1. Run latency benchmarks
        auto results = benchmark.Run();

        std::cout << "Saving latency results to CSV: " << output_path << "\n";
        if (performance::BenchmarkCsvWriter::WriteLatencyResults(output_path, results)) {
            std::cout << "Latency results written to " << output_path << "\n";
        } else {
            std::cerr << "Error: Failed to write latency results to " << output_path << "\n";
            return 1;
        }

        // 2. Run conflict evaluations
        std::cout << "Evaluating conflict probabilities...\n";
        auto conflict_results = benchmark.RunConflictEvaluation();

        std::cout << "Saving conflict results to CSV: " << conflict_path << "\n";
        if (performance::BenchmarkCsvWriter::WriteConflictResults(conflict_path, conflict_results)) {
            std::cout << "Conflict results written to " << conflict_path << "\n";
        } else {
            std::cerr << "Error: Failed to write conflict results to " << conflict_path << "\n";
            return 1;
        }

        // 3. Save abort probability results
        std::cout << "Saving abort probability results to CSV: " << abort_path << "\n";
        if (performance::BenchmarkCsvWriter::WriteAbortProbabilityResults(abort_path, results)) {
            std::cout << "Abort probability results written to " << abort_path << "\n";
        } else {
            std::cerr << "Error: Failed to write abort probability results to " << abort_path << "\n";
            return 1;
        }

        std::cout << "Benchmark run completed successfully!\n";

    } catch (const std::exception& e) {
        std::cerr << "Error running benchmark: " << e.what() << "\n";
        return 1;
    }

    return 0;
}

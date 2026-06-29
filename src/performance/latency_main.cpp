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
        std::cout << "Usage: " << argv[0] << " <config_json_path> [output_csv_path]\n";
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
    std::string output_path = (argc >= 3) ? argv[2] : "benchmark_results.csv";

    try {
        std::cout << "Loading benchmark configuration from: " << config_path << "\n";
        performance::BenchmarkConfig config = performance::BenchmarkConfig::ReadConfig(config_path);

        std::cout << "Running benchmark on " << config.GetWorkloads().size() << " workload(s) and " 
                  << config.GetModels().size() << " model(s)...\n";
        performance::LatencyBenchmark benchmark(config);
        auto results = benchmark.Run();

        std::cout << "Saving results to CSV: " << output_path << "\n";
        if (performance::BenchmarkCsvWriter::WriteResults(output_path, results)) {
            std::cout << "Benchmark completed successfully! Results written to " << output_path << "\n";
        } else {
            std::cerr << "Error: Failed to write results to " << output_path << "\n";
            return 1;
        }

    } catch (const std::exception& e) {
        std::cerr << "Error running benchmark: " << e.what() << "\n";
        return 1;
    }

    return 0;
}

#include <iostream>
#include <memory>
#include <stdexcept>
#include "BenchmarkConfig.h"
#include "LatencyBenchmark.h"
#include "BenchmarkCsvWriter.h"

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cout << "Usage: " << argv[0] << " <config_json_path> [output_latency_phases_csv_path]\n";
        return 1;
    }

    std::string config_path = argv[1];

    try {
        std::cout << "Loading benchmark configuration from: " << config_path << "\n";
        performance::BenchmarkConfig config = performance::BenchmarkConfig::ReadConfig(config_path);

        if (config.GetModels().size() != 1) {
            std::cerr << "Error: latency_phases_main supports exactly one model at a time, but found " 
                      << config.GetModels().size() << " model(s).\n";
            return 1;
        }

        std::string model_name = config.GetModels()[0];
        if (model_name != "SpannerNetworkingOnly" && model_name != "CockroachNetworkingOnly" && model_name != "DSQL" && model_name != "SingleRegionSpanner") {
            std::cerr << "Error: latency_phases_main only supports models (SpannerNetworkingOnly, CockroachNetworkingOnly, DSQL, SingleRegionSpanner), but found model: "
                      << model_name << "\n";
            return 1;
        }

        std::string output_path = (argc >= 3) ? argv[2] : config.GetLatencyPhasesOutputFilepath();

        std::cout << "Running phase benchmark on " << config.GetWorkloads().size() 
                  << " workload(s) using model '" << model_name << "'...\n";

        performance::LatencyBenchmark benchmark(config);

        auto phase_results = benchmark.RunPhaseEvaluation();

        std::cout << "Saving phase latency results to CSV: " << output_path << "\n";
        if (performance::BenchmarkCsvWriter::WritePhaseResults(output_path, phase_results)) {
            std::cout << "Phase latency results written to " << output_path << "\n";
        } else {
            std::cerr << "Error: Failed to write phase latency results to " << output_path << "\n";
            return 1;
        }
    } catch (const std::exception& e) {
        std::cerr << "Error running phase benchmark: " << e.what() << "\n";
        return 1;
    }

    return 0;
}

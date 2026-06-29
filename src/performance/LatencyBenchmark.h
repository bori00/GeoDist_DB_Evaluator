//
// Created by bori on 6/29/26.
//

#pragma once
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include "LatencyEstimator.h"
#include "Workload.h"
#include "DBSize.h"

namespace performance {

class BenchmarkConfig;

struct BenchmarkResult {
    std::shared_ptr<const BenchmarkWorkload> workload;
    std::string model_name;
    std::vector<std::shared_ptr<Latency>> success_latencies;
    std::vector<std::shared_ptr<Latency>> abort_latencies;
};

class LatencyBenchmark {
public:
    using EstimatorCreator = std::function<std::shared_ptr<LatencyEstimator>(const DBSize&, const Workload&)>;

    LatencyBenchmark() = default;
    explicit LatencyBenchmark(const BenchmarkConfig& config);

    void AddWorkload(std::shared_ptr<const BenchmarkWorkload> workload);
    void AddWorkload(const std::string& name, std::shared_ptr<const Workload> workload, std::shared_ptr<const DBSize> db_size);
    void AddModel(const std::string& name, EstimatorCreator creator);
    void AddDefaultModels();

    std::vector<BenchmarkResult> Run() const;

private:
    std::vector<std::shared_ptr<const BenchmarkWorkload>> workloads_;
    std::vector<std::pair<std::string, EstimatorCreator>> models_;
};

} // namespace performance

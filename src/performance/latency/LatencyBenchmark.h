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

struct BenchmarkResult {
    BenchmarkWorkload workload;
    std::string model_name;
    std::vector<std::shared_ptr<Latency>> success_latencies;
    std::vector<std::shared_ptr<Latency>> abort_latencies;
};

class LatencyBenchmark {
public:
    using EstimatorCreator = std::function<std::shared_ptr<LatencyEstimator>(const DBSize&, const Workload&)>;

    LatencyBenchmark() = default;

    void AddWorkload(const std::string& name, const Workload& workload, const DBSize& db_size);
    void AddModel(const std::string& name, EstimatorCreator creator);
    void AddDefaultModels();

    std::vector<BenchmarkResult> Run() const;

private:
    std::vector<BenchmarkWorkload> workloads_;
    std::vector<std::pair<std::string, EstimatorCreator>> models_;
};

} // namespace performance

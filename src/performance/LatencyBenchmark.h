//
// Created by bori on 6/29/26.
//

#pragma once
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include "LatencyAndAbortEstimator.h"
#include "Workload.h"
#include "DBSize.h"
#include "ConflictProbEvaluator.h"

namespace performance {

class BenchmarkConfig;

struct BenchmarkResult {
    std::shared_ptr<const BenchmarkWorkload> workload;
    std::string model_name;
    std::vector<std::shared_ptr<Latency>> success_latencies;
    std::vector<std::shared_ptr<Latency>> abort_latencies;
    std::vector<std::shared_ptr<Latency>> overall_latencies;
    std::vector<std::shared_ptr<AbortRate>> abort_rates;
};

struct ConflictBenchmarkResult {
    std::shared_ptr<const BenchmarkWorkload> workload;
    size_t blocker_txn_index;
    size_t blocked_txn_index;
    ConflictProbability conflict_prob;
};

struct PhaseBenchmarkResult {
    std::shared_ptr<const BenchmarkWorkload> workload;
    std::string model_name;
    std::vector<std::vector<double>> phase_latencies;
};

class LatencyBenchmark {
public:
    using EstimatorCreator = std::function<std::shared_ptr<LatencyAndAbortEstimator>(std::shared_ptr<const DBSize>, const Workload&)>;

    LatencyBenchmark() = default;
    explicit LatencyBenchmark(Environment environment) : environment_(environment) {}
    explicit LatencyBenchmark(const BenchmarkConfig& config);

    void AddWorkload(std::shared_ptr<const BenchmarkWorkload> workload);
    void AddWorkload(const std::string& name, std::shared_ptr<const Workload> workload, std::shared_ptr<const DBSize> db_size);
    void AddModel(const std::string& name, EstimatorCreator creator);
    void AddDefaultModels();

    const Environment& GetEnvironment() const { return environment_; }
    void SetEnvironment(const Environment& environment) { environment_ = environment; }

    std::vector<BenchmarkResult> Run() const;
    std::vector<ConflictBenchmarkResult> RunConflictEvaluation() const;
    std::vector<PhaseBenchmarkResult> RunPhaseEvaluation() const;

private:
    std::vector<std::shared_ptr<const BenchmarkWorkload>> workloads_;
    std::vector<std::pair<std::string, EstimatorCreator>> models_;
    Environment environment_ = kDefaultEnvironment;
};

} // namespace performance

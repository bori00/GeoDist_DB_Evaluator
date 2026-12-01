//
// Created by bori on 6/29/26.
//

#pragma once
#include <string>
#include <vector>
#include <memory>
#include "Workload.h"
#include "../workload/config/Environment.h"

namespace performance {

class BenchmarkConfig {
public:
    BenchmarkConfig() = default;
    explicit BenchmarkConfig(Environment environment)
        : environment_(environment) {}
    
    static BenchmarkConfig ReadConfig(const std::string& filepath);

    const std::vector<std::shared_ptr<const BenchmarkWorkload>>& GetWorkloads() const {
        return workloads_;
    }

    const std::vector<std::string>& GetModels() const {
        return models_;
    }

    const Environment& GetEnvironment() const {
        return environment_;
    }

    void SetEnvironment(const Environment& environment) {
        environment_ = environment;
    }

    const std::string& GetLatencyOutputFilepath() const {
        return latency_output_filepath_;
    }

    void SetLatencyOutputFilepath(const std::string& path) {
        latency_output_filepath_ = path;
    }

    const std::string& GetConflictOutputFilepath() const {
        return conflict_output_filepath_;
    }

    void SetConflictOutputFilepath(const std::string& path) {
        conflict_output_filepath_ = path;
    }

    const std::string& GetAbortOutputFilepath() const {
        return abort_output_filepath_;
    }

    void SetAbortOutputFilepath(const std::string& path) {
        abort_output_filepath_ = path;
    }

    const std::string& GetLatencyPhasesOutputFilepath() const {
        return latency_phases_output_filepath_;
    }

    void SetLatencyPhasesOutputFilepath(const std::string& path) {
        latency_phases_output_filepath_ = path;
    }

private:
    std::vector<std::shared_ptr<const BenchmarkWorkload>> workloads_;
    std::vector<std::string> models_;
    Environment environment_ = kDefaultEnvironment;
    std::string latency_output_filepath_ = "latency_results.csv";
    std::string conflict_output_filepath_ = "conflict_results.csv";
    std::string abort_output_filepath_ = "abort_probability_results.csv";
    std::string latency_phases_output_filepath_ = "latency_phases_results.csv";
};

} // namespace performance

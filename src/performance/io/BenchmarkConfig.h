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

private:
    std::vector<std::shared_ptr<const BenchmarkWorkload>> workloads_;
    std::vector<std::string> models_;
    Environment environment_ = kDefaultEnvironment;
};

} // namespace performance

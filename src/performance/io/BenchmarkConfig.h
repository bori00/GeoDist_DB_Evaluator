//
// Created by bori on 6/29/26.
//

#pragma once
#include <string>
#include <vector>
#include <memory>
#include "Workload.h"

namespace performance {

class BenchmarkConfig {
public:
    BenchmarkConfig() = default;
    
    static BenchmarkConfig ReadConfig(const std::string& filepath);

    const std::vector<std::shared_ptr<const BenchmarkWorkload>>& GetWorkloads() const {
        return workloads_;
    }

    const std::vector<std::string>& GetModels() const {
        return models_;
    }

private:
    std::vector<std::shared_ptr<const BenchmarkWorkload>> workloads_;
    std::vector<std::string> models_;
};

} // namespace performance

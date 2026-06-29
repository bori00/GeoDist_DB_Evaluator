//
// Created by bori on 6/28/26.
//

#pragma once

#include "Workload.h"
#include <string>
#include <memory>

namespace performance {

class WorkloadJsonReader {
public:
    static std::shared_ptr<BenchmarkWorkload> ReadWorkload(const std::string& filepath);
};

} // namespace performance

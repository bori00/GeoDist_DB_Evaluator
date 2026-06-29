//
// Created by bori on 6/29/26.
//

#pragma once
#include <string>
#include <vector>
#include "LatencyBenchmark.h"

namespace performance {

class BenchmarkCsvWriter {
public:
    static bool WriteResults(const std::string& filepath, const std::vector<BenchmarkResult>& results);
    static bool WriteConflictResults(const std::string& filepath, const std::vector<ConflictBenchmarkResult>& results);
};

} // namespace performance

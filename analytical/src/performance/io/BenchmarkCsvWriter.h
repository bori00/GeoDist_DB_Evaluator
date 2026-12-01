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
    static bool WriteLatencyResults(const std::string& filepath,
                                    const std::vector<BenchmarkResult>& results,
                                    bool write_success = true,
                                    bool write_abort = true,
                                    bool write_overall = true);
    static bool WriteAbortProbabilityResults(const std::string& filepath, const std::vector<BenchmarkResult>& results);
    static bool WriteConflictResults(const std::string& filepath, const std::vector<ConflictBenchmarkResult>& results);
    static bool WritePhaseResults(const std::string& filepath, const std::vector<PhaseBenchmarkResult>& results);
};

} // namespace performance

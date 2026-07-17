#pragma once
#include <vector>
#include "LatencyAndAbortEstimator.h"

namespace performance::math {

std::vector<ValueAndProb<double>> Quantize(
    const std::vector<ValueAndProb<double>>& dist,
    double bin_size_ms = 10.0);

} // namespace performance::math

#include "math_utils.h"
#include <cmath>
#include <map>

namespace performance::math {

std::vector<ValueAndProb<double>> Quantize(
    const std::vector<ValueAndProb<double>>& dist,
    double bin_size_ms) {
    
    if (bin_size_ms <= 0.0 || dist.empty()) {
        return dist;
    }

    std::map<double, double> binned;
    for (const auto& vp : dist) {
        // Round to nearest multiple of bin_size_ms
        double binned_val = std::round(vp.value / bin_size_ms) * bin_size_ms;
        binned[binned_val] += vp.prob;
    }

    std::vector<ValueAndProb<double>> result;
    result.reserve(binned.size());
    for (const auto& pair : binned) {
        result.emplace_back(pair.first, pair.second);
    }
    return result;
}

} // namespace performance::math

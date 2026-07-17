#include "math_utils.h"
#include <cmath>
#include <map>
#include <algorithm>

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

void FilterTopCases(std::vector<ValueAndProb<double>>& cases, double coverage_fraction) {
    if (cases.size() <= 2) return;

    // Find the zero-case
    double zero_case_prob = 0.0;
    for (const auto& c : cases) {
        if (c.value == 0.0) {
            zero_case_prob = c.prob;
            break;
        }
    }

    double total_refresh_prob = 1.0 - zero_case_prob;
    double threshold = 1.0 - total_refresh_prob * (1.0 - coverage_fraction);

    // Sort all cases by probability descending
    std::vector<ValueAndProb<double>> sorted_cases = cases;
    std::sort(sorted_cases.begin(), sorted_cases.end(), [](const ValueAndProb<double>& a, const ValueAndProb<double>& b) {
        return a.prob > b.prob;
    });

    std::vector<ValueAndProb<double>> kept_cases;
    double accumulated_prob = 0.0;

    for (size_t i = 0; i < sorted_cases.size(); ++i) {
        kept_cases.push_back(sorted_cases[i]);
        accumulated_prob += sorted_cases[i].prob;
        if (accumulated_prob >= threshold && kept_cases.size() >= 2) {
            break;
        }
    }

    // Always ensure the zero-case (0.0) is included
    bool zero_found = false;
    for (const auto& c : kept_cases) {
        if (c.value == 0.0) {
            zero_found = true;
            break;
        }
    }
    if (!zero_found) {
        for (const auto& c : cases) {
            if (c.value == 0.0) {
                kept_cases.push_back(c);
                break;
            }
        }
    }

    // Renormalize
    double total_prob = 0.0;
    for (const auto& c : kept_cases) {
        total_prob += c.prob;
    }
    if (total_prob > 1e-9) {
        for (auto& c : kept_cases) {
            c.prob /= total_prob;
        }
    }
    cases = std::move(kept_cases);
}

} // namespace performance::math

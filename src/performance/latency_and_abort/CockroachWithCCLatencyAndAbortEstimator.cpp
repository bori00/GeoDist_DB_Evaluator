//
// Created by bori on 7/13/26.
//

#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include <cassert>
#include <cmath>
#include <stdexcept>

namespace performance {

CockroachWithCCLatencyAndAbortEstimator::CockroachWithCCLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      networking_estimator(std::move(db_size), workload) {
    
    double sum = 0.0;
    for (const auto& interval : cockroach_config::kHLCErrorPatterns) {
        sum += interval.prob_error_in_interval;
    }

    if (std::abs(sum - 1.0) > 1e-9) {
        throw std::invalid_argument("Timestamp error probabilities in kHLCErrorPatterns must sum up to 1.0");
    }
    assert(std::abs(sum - 1.0) <= 1e-9);

    double rel_sum = 0.0;
    for (const auto& interval : cockroach_config::kRelativeHLCErrorPatterns) {
        rel_sum += interval.prob_error_in_interval;
    }

    if (std::abs(rel_sum - 1.0) > 1e-9) {
        throw std::invalid_argument("Relative timestamp error probabilities in kRelativeHLCErrorPatterns must sum up to 1.0");
    }
    assert(std::abs(rel_sum - 1.0) <= 1e-9);
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return networking_estimator.GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return networking_estimator.GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> CockroachWithCCLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return networking_estimator.GetAbortRateForTransactionTypes();
}

} // namespace performance

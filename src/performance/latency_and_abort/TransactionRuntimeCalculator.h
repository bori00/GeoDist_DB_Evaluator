#pragma once

#include <memory>
#include "LatencyAndAbortEstimator.h"
#include "AbortRate.h"

namespace performance {

class TransactionRuntimeCalculator {
public:
    static constexpr double kMinProbabilityThreshold = 0.001;

    /**
     * @brief Calculates the expected total transaction runtime distribution considering aborts and retries.
     *        It computes the convolved failure latencies and success latency for each attempt number n,
     *        combining them into a mixture distribution weighted by the probability of succeeding on the nth attempt.
     *        The summation terminates once the probability of reaching the nth attempt drops below 0.1%.
     * @param success_latency The success latency distribution or constant latency.
     * @param abort_latency The abort/failure latency distribution or constant latency.
     * @param abort_rate The attempt-specific or constant abort rates.
     */
    static DistributionOfLatency CalculateExpectedTotalRuntime(
        const std::shared_ptr<Latency>& success_latency,
        const std::shared_ptr<Latency>& abort_latency,
        const std::shared_ptr<AbortRate>& abort_rate);
};

} // namespace performance

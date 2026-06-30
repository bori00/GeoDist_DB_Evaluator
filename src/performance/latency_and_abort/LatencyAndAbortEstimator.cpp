#include "LatencyAndAbortEstimator.h"
#include "latency_utils.h"

namespace performance {

std::vector<std::shared_ptr<Latency>> LatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    auto success_latencies = GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = GetAbortLatencyForTransactionTypes();
    auto abort_rates = GetAbortRateForTransactionTypes();

    std::vector<std::shared_ptr<Latency>> overall_latencies;
    overall_latencies.reserve(success_latencies.size());

    for (size_t i = 0; i < success_latencies.size(); ++i) {
        auto overall_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
            success_latencies[i], abort_latencies[i], abort_rates[i]
        );
        overall_latencies.push_back(std::make_shared<DistributionOfLatency>(overall_dist));
    }
    return overall_latencies;
}

} // namespace performance

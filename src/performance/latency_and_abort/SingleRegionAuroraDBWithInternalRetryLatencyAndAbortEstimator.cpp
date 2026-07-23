#include "SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "latency_utils.h"
#include <cmath>
#include <map>
#include <vector>

namespace performance {

SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload, size_t kMaxInDbAttempts, const Environment& environment)
    : LatencyAndAbortEstimator(db_size, workload, environment),
      kMaxInDbAttempts(kMaxInDbAttempts),
      base_estimator_(std::make_unique<SingleRegionAuroraDBLatencyAndAbortEstimator>(db_size, workload, environment)) {

    int k = kDBSize->kRegionCount;

    const auto& success_latencies_in_DB = base_estimator_->GetSuccessLatenciesInDB();
    const auto& abort_latencies_in_DB = base_estimator_->GetPreCommitInDBLatenciesMs();
    const auto& single_attempt_abort_rates = base_estimator_->GetAbortRateForTransactionTypes();

    size_t num_txns = workload.kTxnTypes.size();
    total_success_latencies_.reserve(num_txns);
    total_abort_latencies_.reserve(num_txns);
    total_abort_rates_after_retries_.reserve(num_txns);
    total_overall_latencies_.reserve(num_txns);

    double p_local = 1.0 / k;
    double p_remote = 1.0 - p_local;

    for (size_t i = 0; i < num_txns; ++i) {
        double success_in_db = success_latencies_in_DB[i]->GetAverage();
        double abort_in_db = abort_latencies_in_DB[i];
        double p_single_abort = single_attempt_abort_rates[i]->GetRate(0);

        // 1. Overall abort rate after kMaxInDbAttempts internal attempts
        double p_total_abort = std::pow(p_single_abort, kMaxInDbAttempts);
        total_abort_rates_after_retries_.push_back(std::make_shared<AbortRate>(p_total_abort));

        // 2. Calculate in-DB success latency distribution using CalculateExpectedTotalRuntimeWithRetries
        auto in_db_abort_latency = std::make_shared<ConstantLatency>(abort_in_db);
        DistributionOfLatency raw_in_db_success_latency_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
            success_latencies_in_DB[i],
            in_db_abort_latency,
            single_attempt_abort_rates[i],
            0.0,
            kMaxInDbAttempts
        );
        // Remove infinity latency if it exists and normalize
        DistributionOfLatency in_db_success_latency_dist = raw_in_db_success_latency_dist.FilterOutValueAndNormalize(
            std::numeric_limits<double>::infinity(),
            success_in_db
        );

        // 2. Calculate the total success latency distribution after retries. Add WRTT for remote clients
        std::vector<ValueAndProb<DistributionOfLatency>> weighted_dists_total_success;
        weighted_dists_total_success.emplace_back(in_db_success_latency_dist, p_local);
        if (p_remote > 0.0) {
            weighted_dists_total_success.emplace_back(in_db_success_latency_dist.Shift(kEnvironment.kWRTTMs), p_remote);
        }
        total_success_latencies_.push_back(std::make_shared<DistributionOfLatency>(
            utils::UnifyLatencyDistributions(weighted_dists_total_success)
        ));

        // 3. Abort latency distribution (when txn fails after kMaxInDbAttempts attempts)
        double abort_lat_in_db = kMaxInDbAttempts * abort_in_db;
        std::vector<ValueAndProb<double>> abort_dist_vps;
        abort_dist_vps.emplace_back(abort_lat_in_db, p_local);
        if (p_remote > 0.0) {
            abort_dist_vps.emplace_back(abort_lat_in_db + kEnvironment.kWRTTMs, p_remote);
        }
        total_abort_latencies_.push_back(std::make_shared<DistributionOfLatency>(abort_dist_vps));

        // 4. Overall latency distribution
        std::vector<ValueAndProb<DistributionOfLatency>> weighted_dists_overall;
        auto in_db_success_latency_ptr = std::make_shared<DistributionOfLatency>(in_db_success_latency_dist);
        const auto& overall_latency_dist_local = utils::CalculateExpectedTotalRuntimeWithRetries(
            in_db_success_latency_ptr, std::make_shared<ConstantLatency>(abort_lat_in_db), total_abort_rates_after_retries_[i]
        );
        weighted_dists_overall.emplace_back(overall_latency_dist_local, p_local);
        if (p_remote > 0.0) {
            const auto& overall_latency_dist_remote = utils::CalculateExpectedTotalRuntimeWithRetries(
                std::make_shared<DistributionOfLatency>(in_db_success_latency_dist.Shift(kEnvironment.kWRTTMs)),
                std::make_shared<DistributionOfLatency>(ConstantLatency(abort_lat_in_db + kEnvironment.kWRTTMs)),
                total_abort_rates_after_retries_[i]
            );
            weighted_dists_overall.emplace_back(overall_latency_dist_remote, p_remote);
        }
        total_overall_latencies_.push_back(std::make_shared<DistributionOfLatency>(
            utils::UnifyLatencyDistributions(weighted_dists_overall)
        ));
    }
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return total_success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return total_abort_latencies_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return total_abort_rates_after_retries_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    return total_overall_latencies_;
}

} // namespace performance
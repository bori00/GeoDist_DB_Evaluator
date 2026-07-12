//
// Created by bori on 7/12/26.
//

#include "SunstormWithAbortsLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include <cmath>

namespace performance {

SunstormWithAbortsLatencyAndAbortEstimator::SunstormWithAbortsLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      underlying_(std::make_unique<SunstormNetworkingOnlyLatencyAndAbortEstimator>(db_size, workload)) {
}

std::vector<std::shared_ptr<Latency>> SunstormWithAbortsLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() {
    return underlying_->GetSuccessLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<Latency>> SunstormWithAbortsLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() {
    return underlying_->GetAbortLatencyForTransactionTypes();
}

std::vector<std::shared_ptr<AbortRate>> SunstormWithAbortsLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return underlying_->GetAbortRateForTransactionTypes();
}

std::vector<double> SunstormWithAbortsLatencyAndAbortEstimator::GetProbAbortDueToInvalidReadSnapshot() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> abort_probs(num_txns, 0.0);

    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_A = kWorkload.kTxnTypes[i].kTxnType;
        const auto& geo = txn_A.kTxnGeoCategory;
        bool is_sr_home = (geo.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo.kLocality == TransactionLocality::Home);
        if (is_sr_home) {
            abort_probs[i] = 0.0;
            continue;
        }

        TxnAccessType access_type = txn_A.GetAccessType();
        double read_time = (access_type == TxnAccessType::WO) ? 0.0 : environment::kInRegionTxnReadTimeMs;
        double snapshot_age_at_verification_time = read_time + environment::kComputeTimeMs + environment::kWRTTMs;

        double prob_no_conflict_overall = 1.0;

        for (size_t j = 0; j < num_txns; ++j) {
            const auto& txn_B_data = kWorkload.kTxnTypes[j];
            double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;
            double nr_concurrent_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, snapshot_age_at_verification_time);

            ConflictProbability cp = GetConflictProbability(i, j); // j is the writer that "overwrites" i
            double p_ww = cp.prob_ww;
            double p_rw = cp.prob_rw;

            prob_no_conflict_overall *= std::pow((1.0 - p_ww) * (1.0 - p_rw), nr_concurrent_B);
        }

        abort_probs[i] = 1.0 - prob_no_conflict_overall;
    }

    return abort_probs;
}

} // namespace performance

#include "LatencyAndAbortEstimator.h"
#include "latency_utils.h"

namespace performance {

LatencyAndAbortEstimator::LatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : kDBSize(std::move(db_size)), kWorkload(workload), kEnvironment(environment) {
    if (kWorkload.kInjectedConflictMatrix.has_value()) {
        blocker_blocked_conflict_matrix_ = *kWorkload.kInjectedConflictMatrix;
    } else {
        size_t num_txns = kWorkload.kTxnTypes.size();
        blocker_blocked_conflict_matrix_.resize(num_txns, std::vector<ConflictProbability>(num_txns));
        for (size_t i = 0; i < num_txns; ++i) {
            for (size_t j = 0; j < num_txns; ++j) {
                blocker_blocked_conflict_matrix_[i][j] = ConflictProbEvaluator::Evaluate(
                    *kWorkload.kTxnTypes[i].kTxnType.kTxnDataAccessPattern,
                    *kWorkload.kTxnTypes[j].kTxnType.kTxnDataAccessPattern,
                    *kDBSize
                );
            }
        }
    }
}

ConflictProbability LatencyAndAbortEstimator::GetConflictProbability(const TxnType& blocker, const TxnType& blocked) const {
    int blocker_idx = GetTransactionTypeIndex(blocker);
    int blocked_idx = GetTransactionTypeIndex(blocked);
    return GetConflictProbability(blocker_idx, blocked_idx);
}

ConflictProbability LatencyAndAbortEstimator::GetConflictProbability(size_t blocker_idx, size_t blocked_idx) const {
    if (blocker_idx >= blocker_blocked_conflict_matrix_.size() || blocked_idx >= blocker_blocked_conflict_matrix_[blocker_idx].size()) {
        throw std::out_of_range("Transaction index out of range for conflict matrix");
    }
    return blocker_blocked_conflict_matrix_[blocker_idx][blocked_idx];
}

const std::vector<std::vector<ConflictProbability>>& LatencyAndAbortEstimator::GetConflictMatrix() const {
    return blocker_blocked_conflict_matrix_;
}

int LatencyAndAbortEstimator::GetTransactionTypeIndex(const TxnType& txn_type) const {
    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        if (kWorkload.kTxnTypes[i].kTxnType == txn_type) {
            return i;
        }
    }
    throw std::invalid_argument("Transaction type not found in workload");
}

std::vector<std::shared_ptr<Latency>> LatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    auto success_latencies = GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = GetAbortLatencyForTransactionTypes();
    auto abort_rates = GetAbortRateForTransactionTypes();

    std::vector<std::shared_ptr<Latency>> overall_latencies;
    overall_latencies.reserve(success_latencies.size());

    for (size_t i = 0; i < success_latencies.size(); ++i) {
        auto overall_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
            success_latencies[i], abort_latencies[i], abort_rates[i], GetBinSizeForOverallLatency()
        );
        overall_latencies.push_back(std::make_shared<DistributionOfLatency>(overall_dist));
    }
    return overall_latencies;
}

} // namespace performance

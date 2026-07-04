#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/config/TxnDataAccessPattern.h"
#include "../workload/contention/ConflictProbEvaluator.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include <cmath>

namespace performance {

SingleRegionAuroraDBLatencyAndAbortEstimator::SingleRegionAuroraDBLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(std::move(db_size), workload) {
    
    int k = kDBSize ? kDBSize->kRegionCount : 1;
    if (k < 1) k = 1;

    success_latencies_in_DB_.reserve(workload.kTxnTypes.size());
    total_success_latencies_.reserve(workload.kTxnTypes.size());
    abort_latencies_.reserve(workload.kTxnTypes.size());
    abort_rates_.reserve(workload.kTxnTypes.size());
    pre_commit_in_DB_latencies_ms_.reserve(workload.kTxnTypes.size());
    commit_in_DB_latencies_ms_.reserve(workload.kTxnTypes.size());

    // 1. First, calculate all latency distributions
    for (const auto& txn_type_data : workload.kTxnTypes) {
        const auto& txn_type = txn_type_data.kTxnType;
        
        double success_latency_in_DB_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalReadKeyCount() > 0) {
            success_latency_in_DB_ms += environment::kInRegionTxnReadTimeMs;
        }
        success_latency_in_DB_ms += environment::kComputeTimeMs;
        if (txn_type.kTxnDataAccessPattern->GetTotalWriteKeyCount() > 0) {
            success_latency_in_DB_ms += environment::kInRegionTxnWriteTimeMs;
        }
        
        success_latencies_in_DB_.push_back(std::make_shared<ConstantLatency>(success_latency_in_DB_ms));

        // Calculate commit and pre-commit latencies inside the DB
        double commit_in_DB_latency_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalWriteKeyCount() > 0) {
            commit_in_DB_latency_ms = environment::kInRegionTxnWriteTimeMs;
        }
        double pre_commit_in_DB_latency_ms = success_latency_in_DB_ms - commit_in_DB_latency_ms;

        pre_commit_in_DB_latencies_ms_.push_back(pre_commit_in_DB_latency_ms);
        commit_in_DB_latencies_ms_.push_back(commit_in_DB_latency_ms);

        // Calculate total success latency distribution
        std::vector<ValueAndProb<double>> success_dist;
        if (k == 1) {
            success_dist.emplace_back(success_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            success_dist.emplace_back(success_latency_in_DB_ms, p_local);
            success_dist.emplace_back(success_latency_in_DB_ms + environment::kWRTTMs, p_remote);
        }
        auto total_success_latency = std::make_shared<DistributionOfLatency>(success_dist);
        total_success_latencies_.push_back(total_success_latency);

        // Calculate abort latency in DB (does not include write time)
        double abort_latency_in_DB_ms = 0.0;
        if (txn_type.kTxnDataAccessPattern->GetTotalReadKeyCount() > 0) {
            abort_latency_in_DB_ms += environment::kInRegionTxnReadTimeMs;
        }
        abort_latency_in_DB_ms += environment::kComputeTimeMs;

        // Calculate total abort latency distribution
        std::vector<ValueAndProb<double>> abort_dist;
        if (k == 1) {
            abort_dist.emplace_back(abort_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            abort_dist.emplace_back(abort_latency_in_DB_ms, p_local);
            abort_dist.emplace_back(abort_latency_in_DB_ms + environment::kWRTTMs, p_remote);
        }
        auto total_abort_latency = std::make_shared<DistributionOfLatency>(abort_dist);
        abort_latencies_.push_back(total_abort_latency);
    }

    // 2. Second, calculate all abort rates
    for (size_t i = 0; i < workload.kTxnTypes.size(); ++i) {
        double p_abort = CalculateAbortProbability(i);
        abort_rates_.push_back(std::make_shared<AbortRate>(p_abort));
    }
}

double SingleRegionAuroraDBLatencyAndAbortEstimator::CalculateAbortProbability(size_t txn_B_idx) const {
    if (txn_B_idx >= kWorkload.kTxnTypes.size()) {
        throw std::out_of_range("Transaction index out of range");
    }

    size_t num_txns = kWorkload.kTxnTypes.size();
    double D_b = success_latencies_in_DB_[txn_B_idx]->GetAverage();

    // 1. Term 1: P(there exists an RW antidependency T_a -> T_b)
    // P_in = 1 - \prod_A (1 - P_RW(A, B))^(R_A * (D_a + D_b))
    double p_no_in = 1.0;
    for (size_t a_idx = 0; a_idx < num_txns; ++a_idx) {
        const auto& txn_A = kWorkload.kTxnTypes[a_idx].kTxnType;
        double D_a = success_latencies_in_DB_[a_idx]->GetAverage();
        double R_A = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[a_idx].kProportion;
        
        ConflictProbability cp = ConflictProbEvaluator::Evaluate(
            *txn_A.kTxnDataAccessPattern,
            *kWorkload.kTxnTypes[txn_B_idx].kTxnType.kTxnDataAccessPattern,
            *kDBSize
        );
        double p_rw = cp.prob_rw;
        double nr_concurrent_A = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(R_A, D_a + D_b);
        p_no_in *= std::pow(1.0 - p_rw, nr_concurrent_A);
    }
    double p_in = 1.0 - p_no_in;

    // 2 & 3. Term 2 & 3: Outgoing RW antidependency (T_b -> T_c) and commit probability
    double p_no_out_and_commit = 1.0;
    for (size_t c_idx = 0; c_idx < num_txns; ++c_idx) {
        const auto& txn_C = kWorkload.kTxnTypes[c_idx].kTxnType;
        double D_c = success_latencies_in_DB_[c_idx]->GetAverage();
        double R_C = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[c_idx].kProportion;
        
        ConflictProbability cp = ConflictProbEvaluator::Evaluate(
            *kWorkload.kTxnTypes[txn_B_idx].kTxnType.kTxnDataAccessPattern,
            *txn_C.kTxnDataAccessPattern,
            *kDBSize
        );
        double p_rw = cp.prob_rw;

        // For C to be concurrent with B, and still commit earlier than B, it must have started at most before B started
        // and at least pre_commit_time_C before the commit time of B. This results in a time interval of length
        // D_C + pre_commit_time_B - pre_commit_time_C.
        double nr_concurrent_earlier_commit_C = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(R_C, D_c + pre_commit_in_DB_latencies_ms_[txn_B_idx] - pre_commit_in_DB_latencies_ms_[c_idx]);

        p_no_out_and_commit *= std::pow(1.0 - p_rw, nr_concurrent_earlier_commit_C);
    }
    double p_out_and_commit = 1.0 - p_no_out_and_commit;

    return p_in * p_out_and_commit;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() {
    return total_success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() {
    return abort_latencies_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() {
    return abort_rates_;
}

const std::vector<std::shared_ptr<Latency>>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatenciesInDB() const {
    return success_latencies_in_DB_;
}

const std::vector<double>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetPreCommitInDBLatenciesMs() const {
    return pre_commit_in_DB_latencies_ms_;
}

const std::vector<double>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetCommitInDBLatenciesMs() const {
    return commit_in_DB_latencies_ms_;
}

} // namespace performance

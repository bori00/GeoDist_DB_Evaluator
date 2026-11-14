#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/config/TxnDataAccessPattern.h"
#include "../workload/contention/ConflictProbEvaluator.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include <cmath>
#include "latency_utils.h"

namespace performance {

SingleRegionAuroraDBLatencyAndAbortEstimator::SingleRegionAuroraDBLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : LatencyAndAbortEstimator(std::move(db_size), workload, environment) {
    
    int k = kDBSize ? kDBSize->kRegionCount : 1;
    if (k < 1) k = 1;

    success_latencies_in_DB_.reserve(workload.kTxnTypes.size());
    total_success_latencies_.reserve(workload.kTxnTypes.size());
    abort_latencies_.reserve(workload.kTxnTypes.size());
    abort_rates_.reserve(workload.kTxnTypes.size());
    pre_commit_in_DB_latencies_ms_.reserve(workload.kTxnTypes.size());

    // 1. First, calculate all latency distributions
    for (const auto& txn_type_data : workload.kTxnTypes) {
        const auto& txn_type = txn_type_data.kTxnType;
        
        // Calculate abort latency / pre-commit latency in DB (does not include write time)
        double abort_latency_in_DB_ms = 0.0;
        TxnAccessType access_type = txn_type.GetAccessType();
        if (access_type == TxnAccessType::RO || access_type == TxnAccessType::RW) {
            abort_latency_in_DB_ms += kEnvironment.kInRegionTxnReadTimeMs;
        }
        abort_latency_in_DB_ms += kEnvironment.kComputeTimeMs;

        pre_commit_in_DB_latencies_ms_.push_back(abort_latency_in_DB_ms);

        // Success latency in DB includes write time if it exists
        double success_latency_in_DB_ms = abort_latency_in_DB_ms;
        if (access_type == TxnAccessType::WO || access_type == TxnAccessType::RW) {
            success_latency_in_DB_ms += kEnvironment.kInRegionTxnWriteTimeMs;
        }
        
        success_latencies_in_DB_.push_back(std::make_shared<ConstantLatency>(success_latency_in_DB_ms));

        // Calculate total success latency distribution
        std::vector<ValueAndProb<double>> success_dist;
        if (k == 1) {
            success_dist.emplace_back(success_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            success_dist.emplace_back(success_latency_in_DB_ms, p_local);
            success_dist.emplace_back(success_latency_in_DB_ms + kEnvironment.kWRTTMs, p_remote);
        }
        auto total_success_latency = std::make_shared<DistributionOfLatency>(success_dist);
        total_success_latencies_.push_back(total_success_latency);

        // Calculate total abort latency distribution
        std::vector<ValueAndProb<double>> abort_dist;
        if (k == 1) {
            abort_dist.emplace_back(abort_latency_in_DB_ms, 1.0);
        } else {
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;
            abort_dist.emplace_back(abort_latency_in_DB_ms, p_local);
            abort_dist.emplace_back(abort_latency_in_DB_ms + kEnvironment.kWRTTMs, p_remote);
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

    // Phase-aware window refinement: T_a acquires SIREAD locks halfway through its read phase and holds them
    // until commit (duration: D_a - 0.5 * ReadTime_A). For T_b's write at pre_commit_B to hit T_a's active lock,
    // T_a must start in a window of length W_in = D_a - 0.5 * ReadTime_A.
    double p_no_in = 1.0;
    for (size_t a_idx = 0; a_idx < num_txns; ++a_idx) {
        const auto& txn_A = kWorkload.kTxnTypes[a_idx].kTxnType;
        double D_a = success_latencies_in_DB_[a_idx]->GetAverage();
        double R_A = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[a_idx].kProportion;
        
        ConflictProbability cp = GetConflictProbability(a_idx, txn_B_idx);
        double p_rw = cp.prob_rw;

        double W_in = D_a - 0.5 * kEnvironment.kInRegionTxnReadTimeMs;
        if (W_in < 0.0) W_in = 0.0;

        double nr_concurrent_A = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(R_A, W_in);
        p_no_in *= utils::GetNoConflictProbabilityForNTransactions(p_rw, nr_concurrent_A);
    }
    double p_in = 1.0 - p_no_in;

    // 2 & 3. Term 2 & 3: Outgoing RW antidependency (T_b -> T_c) and commit probability
    // P_out_and_commit = 1 - \prod_C (1 - P_RW(B, C))^(R_C * W_out_commit)
    // Phase-aware window refinement: T_b acquires SIREAD locks at 0.5 * ReadTime_B and reaches commit at pre_commit_B.
    // For T_c to form an outgoing RW anti-dependency T_b -> T_c AND commit before T_b finishes, T_c's commit timestamp
    // must fall between T_b's read lock acquisition and T_b's commit check. This defines an arrival window length of:
    // W_out_commit = pre_commit_B - 0.5 * ReadTime_B, replacing the pessimistic D_c + pre_commit_B - pre_commit_C formula.
    double p_no_out_and_commit = 1.0;
    double W_out_commit = pre_commit_in_DB_latencies_ms_[txn_B_idx] - 0.5 * kEnvironment.kInRegionTxnReadTimeMs;
    if (W_out_commit < 0.0) W_out_commit = 0.0;

    for (size_t c_idx = 0; c_idx < num_txns; ++c_idx) {
        const auto& txn_C = kWorkload.kTxnTypes[c_idx].kTxnType;
        double R_C = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[c_idx].kProportion;
        
        ConflictProbability cp = GetConflictProbability(txn_B_idx, c_idx);
        double p_rw = cp.prob_rw;

        double nr_concurrent_earlier_commit_C = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(R_C, W_out_commit);
        p_no_out_and_commit *= utils::GetNoConflictProbabilityForNTransactions(p_rw, nr_concurrent_earlier_commit_C);
    }
    double p_out_and_commit = 1.0 - p_no_out_and_commit;

    // WW conflict (first-committer-wins): T_b aborts if a conflicting writer commits between T_b's snapshot and its write.
    double p_no_ww = 1.0;
    double W_ww = pre_commit_in_DB_latencies_ms_[txn_B_idx];
    for (size_t a_idx = 0; a_idx < num_txns; ++a_idx) {
        double R_A = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[a_idx].kProportion;
        double p_ww = GetConflictProbability(a_idx, txn_B_idx).prob_ww;

        double nr_concurrent_A = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(R_A, W_ww);
        p_no_ww *= utils::GetNoConflictProbabilityForNTransactions(p_ww, nr_concurrent_A);
    }

    return 1.0 - (1.0 - p_in * p_out_and_commit) * p_no_ww;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return total_success_latencies_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return abort_latencies_;
}

std::vector<std::shared_ptr<AbortRate>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates_;
}

const std::vector<std::shared_ptr<Latency>>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetSuccessLatenciesInDB() const {
    return success_latencies_in_DB_;
}

const std::vector<double>& SingleRegionAuroraDBLatencyAndAbortEstimator::GetPreCommitInDBLatenciesMs() const {
    return pre_commit_in_DB_latencies_ms_;
}

std::vector<std::shared_ptr<Latency>> SingleRegionAuroraDBLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    int k = kDBSize ? kDBSize->kRegionCount : 1;
    if (k < 1) k = 1;

    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<std::shared_ptr<Latency>> overall_latencies;
    overall_latencies.reserve(num_txns);

    for (size_t i = 0; i < num_txns; ++i) {
        double success_in_db = success_latencies_in_DB_[i]->GetAverage();
        double abort_in_db = pre_commit_in_DB_latencies_ms_[i];

        if (k == 1) {
            auto success_lat = std::make_shared<ConstantLatency>(success_in_db);
            auto abort_lat = std::make_shared<ConstantLatency>(abort_in_db);
            auto overall_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
                success_lat, abort_lat, abort_rates_[i]
            );
            overall_latencies.push_back(std::make_shared<DistributionOfLatency>(overall_dist));
        } else {
            // Local transactions
            auto local_success = std::make_shared<ConstantLatency>(success_in_db);
            auto local_abort = std::make_shared<ConstantLatency>(abort_in_db);
            auto local_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
                local_success, local_abort, abort_rates_[i]
            ).GetDistribution();

            // Remote transactions
            auto remote_success = std::make_shared<ConstantLatency>(success_in_db + kEnvironment.kWRTTMs);
            auto remote_abort = std::make_shared<ConstantLatency>(abort_in_db + kEnvironment.kWRTTMs);
            auto remote_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
                remote_success, remote_abort, abort_rates_[i]
            ).GetDistribution();

            // Mix them
            std::map<double, double> mixture_map;
            double p_local = 1.0 / k;
            double p_remote = 1.0 - p_local;

            for (const auto& vp : local_dist) {
                mixture_map[vp.value] += vp.prob * p_local;
            }
            for (const auto& vp : remote_dist) {
                mixture_map[vp.value] += vp.prob * p_remote;
            }

            overall_latencies.push_back(std::make_shared<DistributionOfLatency>(mixture_map));
        }
    }
    return overall_latencies;
}

} // namespace performance

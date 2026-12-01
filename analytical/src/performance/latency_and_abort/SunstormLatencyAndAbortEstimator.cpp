//
// Created by bori on 7/12/26.
//

#include "SunstormLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include "latency_utils.h"
#include <cmath>
#include <stdexcept>

namespace performance {

SunstormLatencyCategory::SunstormLatencyCategory(const TxnType& txn_type, const Environment& env)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      replication(txn_type.kTxnGeoCategory.kDataReplication),
      access_type(txn_type.GetAccessType()),
      env(env) {
    if (replication == TransactionDataReplication::MRR) {
        throw std::invalid_argument("MRR is not supported by Sunstorm");
    }
}

bool SunstormLatencyCategory::Matches(const TxnType& txn_type) const {
    SunstormLatencyCategory temp(txn_type, env);
    return *this == temp;
}

void SunstormLatencyCategory::CalculateLatencies() const {
    double read_time = (access_type == TxnAccessType::WO) ? 0.0 : env.kInRegionTxnReadTimeMs;
    double compute_time = env.kComputeTimeMs;
    double write_time = (access_type == TxnAccessType::RO) ? 0.0 : env.kInRegionTxnWriteTimeMs;

    double success_latency_ms = 0.0;
    double abort_latency_ms = 0.0;

    if (distribution.write_value == TxnDataDistribution::SR && locality == TransactionLocality(TransactionLocality::Home)) {
        success_latency_ms = read_time + compute_time + write_time;
        abort_latency_ms = read_time + compute_time;
    } else {
        success_latency_ms = read_time + compute_time + write_time + env.kWRTTMs;
        abort_latency_ms = read_time + compute_time + env.kWRTTMs;
    }

    overlap_time_ms = read_time + compute_time;

    success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

SunstormLatencyAndAbortEstimator::SunstormLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : CachingCategoricalLatencyAndAbortEstimator<SunstormLatencyCategory>(std::move(db_size), workload, environment) {
    PopulateCache();
}

std::vector<std::shared_ptr<AbortRate>> SunstormLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> p_abort_1 = GetProbAbortDueToInvalidReadSnapshot();
    std::vector<double> p_abort_2 = GetProbAbortDueToMRTxnSIRules();
    std::vector<double> p_abort_3 = GetProbAbortDueToPorstgreSQLSIRules();

    std::vector<double> p_abort_4 = GetProbAbortDueToWWConflict();

    std::vector<std::shared_ptr<AbortRate>> results;
    results.reserve(num_txns);
    for (size_t i = 0; i < num_txns; ++i) {
        double p_no_abort = (1.0 - p_abort_1[i]) * (1.0 - p_abort_2[i]) * (1.0 - p_abort_3[i]) * (1.0 - p_abort_4[i]);
        double p_abort = 1.0 - p_no_abort;
        results.push_back(std::make_shared<AbortRate>(p_abort));
    }
    return results;
}

std::vector<double> SunstormLatencyAndAbortEstimator::GetProbAbortDueToInvalidReadSnapshot() const {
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
        double read_time = (access_type == TxnAccessType::WO) ? 0.0 : kEnvironment.kInRegionTxnReadTimeMs;
        double snapshot_age_at_verification_time = read_time + kEnvironment.kComputeTimeMs + kEnvironment.kWRTTMs;

        double prob_no_conflict_overall = 1.0;

        for (size_t j = 0; j < num_txns; ++j) {
            const auto& txn_B_data = kWorkload.kTxnTypes[j];
            double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;
            double nr_concurrent_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, snapshot_age_at_verification_time);

            ConflictProbability cp = GetConflictProbability(i, j); // j is the writer that "overwrites" i
            double p_ww = cp.prob_ww;
            double p_rw = cp.prob_rw;

            double p_single = 1.0 - (1.0 - p_ww) * (1.0 - p_rw);
            prob_no_conflict_overall *= utils::GetNoConflictProbabilityForNTransactions(p_single, nr_concurrent_B);
        }

        abort_probs[i] = 1.0 - prob_no_conflict_overall;
    }

    return abort_probs;
}

std::vector<double> SunstormLatencyAndAbortEstimator::GetProbAbortDueToWWConflict() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> abort_probs(num_txns, 0.0);

    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_A = kWorkload.kTxnTypes[i].kTxnType;
        const auto& geo = txn_A.kTxnGeoCategory;
        bool is_sr_home = (geo.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo.kLocality == TransactionLocality::Home);
        // Non-SR-home txns: WW is already covered by GetProbAbortDueToInvalidReadSnapshot.
        if (!is_sr_home) {
            continue;
        }

        TxnAccessType access_type = txn_A.GetAccessType();
        double read_time = (access_type == TxnAccessType::WO) ? 0.0 : kEnvironment.kInRegionTxnReadTimeMs;
        double snapshot_age_at_write_time = read_time + kEnvironment.kComputeTimeMs;

        double prob_no_conflict_overall = 1.0;

        for (size_t j = 0; j < num_txns; ++j) {
            const auto& txn_B_data = kWorkload.kTxnTypes[j];
            double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;
            double nr_concurrent_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, snapshot_age_at_write_time);

            double p_ww = GetConflictProbability(j, i).prob_ww;
            prob_no_conflict_overall *= utils::GetNoConflictProbabilityForNTransactions(p_ww, nr_concurrent_B);
        }

        abort_probs[i] = 1.0 - prob_no_conflict_overall;
    }

    return abort_probs;
}

std::vector<double> SunstormLatencyAndAbortEstimator::GetProbAbortDueToMRTxnSIRules() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> abort_probs(num_txns, 0.0);

    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_A = kWorkload.kTxnTypes[i].kTxnType;
        const auto& geo_A = txn_A.kTxnGeoCategory;
        bool A_is_mr = !(geo_A.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo_A.kLocality == TransactionLocality::Home);

        TxnAccessType access_type = txn_A.GetAccessType();
        double A_read_time_ms = (access_type == TxnAccessType::WO) ? 0.0 : kEnvironment.kInRegionTxnReadTimeMs;
        double A_cross_region_communication_time_ms = (A_is_mr) ? kEnvironment.kWRTTMs * 0.5 : 0.0;
        double A_txn_age_at_verification_time_ms = A_read_time_ms + kEnvironment.kComputeTimeMs + A_cross_region_communication_time_ms;

        double prob_no_conflict_overall = 1.0;

        for (size_t j = 0; j < num_txns; ++j) {
            const auto& txn_B_data = kWorkload.kTxnTypes[j];
            const auto& geo_B = txn_B_data.kTxnType.kTxnGeoCategory;
            bool B_is_mr = !(geo_B.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo_B.kLocality == TransactionLocality::Home);

            if (not (A_is_mr or B_is_mr)) {
                continue;
            }

            double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;

            ConflictProbability cp = GetConflictProbability(j, i);
            double p_in_RW_conflict = cp.prob_rw;
            double p_out_RW_conflict = cp.prob_wr;

            double nr_concurrent_prepared_B;
            if (B_is_mr) {
                // A multi-region transaction B stays in the PREPARED state for 1.0 * WRTT in its home region
                // (sending Phase 2 vote requests and waiting for responses) and 0.5 * WRTT in the R-1 remote participant regions.
                // Taking the region-weighted average yields: (1/R)*1.0*WRTT + ((R-1)/R)*0.5*WRTT = (0.5 + 0.5/R) * WRTT.
                double r_count = (kDBSize && kDBSize->kRegionCount > 0) ? static_cast<double>(kDBSize->kRegionCount) : 3.0;
                nr_concurrent_prepared_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, kEnvironment.kWRTTMs * (0.5 + 0.5 / r_count));
            } else {
                // SR-home transactions are prepared for as long as the writes have not succeeded
                nr_concurrent_prepared_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, kEnvironment.kInRegionTxnWriteTimeMs);
            }

            double nr_concurrent_committed_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, A_txn_age_at_verification_time_ms);
            double nr_concurrent_prepared_or_committed_B = nr_concurrent_prepared_B + nr_concurrent_committed_B;

            double prob_no_abort_in_conflict = utils::GetNoConflictProbabilityForNTransactions(p_in_RW_conflict, nr_concurrent_prepared_B);
            double prob_no_abort_out_conflict = utils::GetNoConflictProbabilityForNTransactions(p_out_RW_conflict, nr_concurrent_prepared_or_committed_B);

            prob_no_conflict_overall *= prob_no_abort_in_conflict * prob_no_abort_out_conflict;
        }

        abort_probs[i] = 1.0 - prob_no_conflict_overall;
    }

    return abort_probs;
}

std::vector<double> SunstormLatencyAndAbortEstimator::GetProbAbortDueToPorstgreSQLSIRules() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> abort_probs(num_txns, 0.0);

    std::vector<double> in_RW_conflict_probs = CalculateProbInRWConflictForAllTxnTypes();

    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_A = kWorkload.kTxnTypes[i].kTxnType;
        const auto& geo_A = txn_A.kTxnGeoCategory;
        bool A_is_mr = !(geo_A.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo_A.kLocality == TransactionLocality::Home);

        TxnAccessType access_type = txn_A.GetAccessType();
        double A_read_time_ms = (access_type == TxnAccessType::WO) ? 0.0 : kEnvironment.kInRegionTxnReadTimeMs;
        double A_cross_region_communication_time_ms = (A_is_mr) ? kEnvironment.kWRTTMs * 0.5 : 0.0;
        double A_txn_age_at_verification_time_ms = A_read_time_ms + kEnvironment.kComputeTimeMs + A_cross_region_communication_time_ms;

        double prob_no_conflict_overall = 1.0;

        // Case 1: txn_A is T3, txn_B is T2, txn_B has in-conflict. txn_A gets aborted if
        // 1.a. T2 is already committed at the time when the verification is applied, (no matter whether T2 and T3 are MR or not)
        // 1.b. T2 is prepared and both T2 and T3 are SR-home at the time the verification is applied
        for (size_t j = 0; j < num_txns; ++j) {
            const auto& txn_B_data = kWorkload.kTxnTypes[j];
            const auto& geo_B = txn_B_data.kTxnType.kTxnGeoCategory;
            bool B_is_mr = !(geo_B.kDistribution.write_value == TxnDataDistribution::SR &&
                           geo_B.kLocality == TransactionLocality::Home);

            double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;

            double prob_txn_B_has_in_RW_conflict = in_RW_conflict_probs[j];

            ConflictProbability cp = GetConflictProbability(j, i);
            double prob_B_to_A_RW_conflict = cp.prob_rw;

            double nr_concurrent_prepared_B;
            if (B_is_mr) {
                // A multi-region transaction B stays in the PREPARED state for 1.0 * WRTT in its home region
                // (sending Phase 2 vote requests and waiting for responses) and 0.5 * WRTT in the R-1 remote participant regions.
                // Taking the region-weighted average yields: (1/R)*1.0*WRTT + ((R-1)/R)*0.5*WRTT = (0.5 + 0.5/R) * WRTT.
                double r_count = (kDBSize && kDBSize->kRegionCount > 0) ? static_cast<double>(kDBSize->kRegionCount) : 3.0;
                nr_concurrent_prepared_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, kEnvironment.kWRTTMs * (0.5 + 0.5 / r_count));
            } else {
                // SR-home transactions are prepared for as long as the writes have not succeeded
                nr_concurrent_prepared_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, kEnvironment.kInRegionTxnWriteTimeMs);
            }

            double nr_concurrent_committed_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, A_txn_age_at_verification_time_ms);

            double prob_no_abort_1_a_if_B_has_in_RW_conflict = utils::GetNoConflictProbabilityForNTransactions(prob_B_to_A_RW_conflict, nr_concurrent_committed_B);
            double prob_no_abort_1_b_if_B_has_in_RW_conflict = (!A_is_mr && !B_is_mr) ? utils::GetNoConflictProbabilityForNTransactions(prob_B_to_A_RW_conflict, nr_concurrent_prepared_B) : 1.0;

            double prob_no_abort = (1 - prob_txn_B_has_in_RW_conflict) + prob_txn_B_has_in_RW_conflict * prob_no_abort_1_a_if_B_has_in_RW_conflict * prob_no_abort_1_b_if_B_has_in_RW_conflict;

            prob_no_conflict_overall *= prob_no_abort;
        }

        // Case 2: txn_A is T2, txn_B is T3, txn_A has in-conflict. txn_A gets aborted if
        // 2.a. T2 is active at the time when the verification is applied on T3, and both T2 and T3 are SR-home
        if (!A_is_mr) {
            double prob_txn_A_has_in_RW_conflict = in_RW_conflict_probs[i];

            double prob_no_abort_case_2_if_A_has_in_RW_conflict = 1.0;

            for (size_t j = 0; j < num_txns; ++j) {
                const auto& txn_B_data = kWorkload.kTxnTypes[j];
                const auto& geo_B = txn_B_data.kTxnType.kTxnGeoCategory;
                bool B_is_mr = !(geo_B.kDistribution.write_value == TxnDataDistribution::SR &&
                               geo_B.kLocality == TransactionLocality::Home);

                if (B_is_mr) continue;

                double txn_B_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;

                ConflictProbability cp = GetConflictProbability(j, i);
                double prob_B_to_A_RW_conflict = cp.prob_wr;

                double potential_B_start_time_interval_ms = A_txn_age_at_verification_time_ms;

                double nr_concurrent_earlier_verified_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, potential_B_start_time_interval_ms);

                prob_no_abort_case_2_if_A_has_in_RW_conflict *= std::pow(prob_B_to_A_RW_conflict, nr_concurrent_earlier_verified_B);
            }

            prob_no_conflict_overall *= (1 - prob_txn_A_has_in_RW_conflict) + prob_txn_A_has_in_RW_conflict * prob_no_abort_case_2_if_A_has_in_RW_conflict;
        }

        abort_probs[i] = 1.0 - prob_no_conflict_overall;
    }

    return abort_probs;
}

double SunstormLatencyAndAbortEstimator::CalculateProbInRWConflict(size_t txn_idx) const {
    if (txn_idx >= kWorkload.kTxnTypes.size()) {
        throw std::out_of_range("Transaction index out of range");
    }

    size_t num_txns = kWorkload.kTxnTypes.size();
    auto success_latencies = GetSuccessLatencyForTransactionTypes();

    // txn_idx is the WRITER (A) receiving an incoming RW conflict (B -> A)
    const auto& txn_A_data = kWorkload.kTxnTypes[txn_idx];
    const auto& geo_A = txn_A_data.kTxnType.kTxnGeoCategory;
    bool A_is_mr = !(geo_A.kDistribution.write_value == TxnDataDistribution::SR &&
                     geo_A.kLocality == TransactionLocality::Home);

    TxnAccessType access_type_A = txn_A_data.kTxnType.GetAccessType();
    double write_time_A = (access_type_A == TxnAccessType::RO) ? 0.0 : kEnvironment.kInRegionTxnWriteTimeMs;

    double r_count = (kDBSize && kDBSize->kRegionCount > 0) ? static_cast<double>(kDBSize->kRegionCount) : 3.0;
    double active_write_intent_i;
    if (A_is_mr) {
        active_write_intent_i = write_time_A + (0.5 + 0.5 / r_count) * kEnvironment.kWRTTMs;
    } else {
        active_write_intent_i = write_time_A;
    }

    double prob_no_conflict = 1.0;

    for (size_t j = 0; j < num_txns; ++j) {
        // j is the READER (B) forming the RW anti-dependency B -> A
        double p_rw = GetConflictProbability(j, txn_idx).prob_rw;

        const auto& txn_B_data = kWorkload.kTxnTypes[j];
        TxnAccessType access_type_B = txn_B_data.kTxnType.GetAccessType();
        double read_time_B = (access_type_B == TxnAccessType::WO) ? 0.0 : kEnvironment.kInRegionTxnReadTimeMs;

        double duration_j = success_latencies[j]->GetAverage();
        double active_read_lock_j = std::max(0.0, duration_j - (read_time_B / 2.0));

        double overlap_time = active_read_lock_j + active_write_intent_i;

        double txn_j_tps = kWorkload.kTxnPerSecond * txn_B_data.kProportion;
        double nr_concurrent_txn_j = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_j_tps, overlap_time);

        prob_no_conflict *= utils::GetNoConflictProbabilityForNTransactions(p_rw, nr_concurrent_txn_j);
    }

    return 1.0 - prob_no_conflict;
}

std::vector<double> SunstormLatencyAndAbortEstimator::CalculateProbInRWConflictForAllTxnTypes() const {
    size_t num_txns = kWorkload.kTxnTypes.size();
    std::vector<double> probs(num_txns);
    for (size_t i = 0; i < num_txns; ++i) {
        probs[i] = CalculateProbInRWConflict(i);
    }
    return probs;
}

} // namespace performance

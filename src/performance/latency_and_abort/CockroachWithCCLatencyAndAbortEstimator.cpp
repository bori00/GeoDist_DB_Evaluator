//
// Created by bori on 7/13/26.
//

#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include <cassert>
#include <cmath>
#include <stdexcept>

#include "ConcurrentTransactionCountEstimator.h"

namespace performance {

CockroachWithCCLatencyAndAbortEstimator::CockroachWithCCLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size, const Workload& workload)
    : LatencyAndAbortEstimator(db_size, workload),
      networking_estimator(std::move(db_size), workload) {
    
    double rel_sum = 0.0;
    for (const auto& pattern : cockroach_config::kHLCRelativeErrorPatterns) {
        rel_sum += pattern.prob;
    }

    if (std::abs(rel_sum - 1.0) > 1e-9) {
        throw std::invalid_argument("Relative timestamp error probabilities in kHLCRelativeErrorPatterns must sum up to 1.0");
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

DistributionOfLatency CockroachWithCCLatencyAndAbortEstimator::GetStallTimeDistributionForWaitingForWriteIntent(double since_txn_start_ms, LockToAcquire lock_to_acquire, const TxnType& stalled_txn_type) const {
    // All timestamps are considered relative to the start time of the transaction in question (whose stall time is getting computed).
    // Thus, transactions which can cause a stall are the ones which have a timestamp lower than that of our txn, so a timestamp < 0.

    std::map<double, double> stall_time_and_prob;

    double total_prob = 0;

    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        // Q1: how many transactions of type i are currently in the write intents phase with a start timestamp < 0, if the error pattern is the given one?
        // Q2: how many transactions from Q1 are expected to conflict with our transaction (in that our transaction would get stalled)?

        double txn_type_tps = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[i].kProportion;
        const auto& txn_type_phase_latencies = networking_estimator.GetPhaseLatencies(kWorkload.kTxnTypes[i].kTxnType);
        double txn_type_write_intent_stage_length_ms = txn_type_phase_latencies.write_intent_stored;
        double txn_type_time_to_write_intent_stage_ms = txn_type_phase_latencies.no_contention_phase_1 + txn_type_phase_latencies.read_timestamp_marked;
        double txns_in_write_intent_stored_stage_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_type_tps, txn_type_write_intent_stage_length_ms);

        // Blocker start time range relative to our start time:
        double real_min_start_time_ms = since_txn_start_ms - txn_type_time_to_write_intent_stage_ms - txn_type_write_intent_stage_length_ms;
        double real_max_start_time_ms = since_txn_start_ms - txn_type_time_to_write_intent_stage_ms;

        const ConflictProbability& conflict_probs = ConflictProbEvaluator::Evaluate(*kWorkload.kTxnTypes[i].kTxnType.kTxnDataAccessPattern, *stalled_txn_type.kTxnDataAccessPattern, *kDBSize);
        double conflict_prob_per_txn = lock_to_acquire == LockToAcquire::READ ? conflict_probs.prob_wr : conflict_probs.prob_ww;

        for (const ValueAndProb<double>& clock_error_and_prob : cockroach_config::kHLCRelativeErrorPatterns) {
            double clock_error = clock_error_and_prob.value;
            double scenario_prob = clock_error_and_prob.prob;

            double with_error_min_start_time_ms = real_min_start_time_ms + clock_error;
            double with_error_max_start_time_ms = real_max_start_time_ms + clock_error;

            if (with_error_min_start_time_ms >= 0.0) {
                // All blocker logical timestamps are higher than ours, so they can't cause a stall.
                continue;
            }

            // Calculate the fraction of the blocker start-time interval that lies below 0 logically.
            double fraction = 1.0;
            if (with_error_max_start_time_ms > 0.0) {
                fraction = -with_error_min_start_time_ms / (with_error_max_start_time_ms - with_error_min_start_time_ms);
            }
            scenario_prob *= fraction;

            double txn_in_write_intent_stored_staged_and_negative_timestamp_count = txns_in_write_intent_stored_stage_count * scenario_prob;

            // Simplified estimation of the average remaining execution duration (stall time)
            // for the blocker transactions that logically precede the stalled transaction:
            // - When fraction is 1.0 (all blockers logically precede us), they are uniformly distributed,
            //   yielding an average stall duration of stage_length / 2.0.
            // - When fraction is less than 1.0, the term (1 - fraction + fraction / 2.0) * stage_length
            //   models the average remaining duration of the active write intent.
            double stall_time_ms = (1 - fraction + fraction / 2.0) * txn_type_write_intent_stage_length_ms;

            double stall_prob = 1.0 - std::pow(1 - conflict_prob_per_txn, txn_in_write_intent_stored_staged_and_negative_timestamp_count);
            stall_time_and_prob[stall_time_ms] += stall_prob;
            total_prob += stall_prob;
        }
    }

    // Include the remaining probability as 0.0 stall time.
    if (total_prob < 1.0 - 1e-9) {
        stall_time_and_prob[0.0] += (1.0 - total_prob);
    }
    return DistributionOfLatency(stall_time_and_prob);
}

} // namespace performance

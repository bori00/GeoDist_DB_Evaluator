//
// Created by bori on 6/26/26.
//

#include "DSQLLatencyAndAbortEstimator.h"
#include <stdexcept>
#include "../workload/config/TxnDataAccessPattern.h"
#include "DSQLWithReadWaitLatencyAndAbortEstimator.h"

#include "ConcurrentTransactionCountEstimator.h"
#include "ConflictProbEvaluator.h"

namespace performance {

DSQLWithReadWaitLatencyAndAbortEstimator::DSQLWithReadWaitLatencyAndAbortEstimator(const DBSize& db_size, const Workload& workload) {
    size_t txn_type_count = workload.kTxnTypes.size();

    // 1. Precalculate WR conflict probabilities between each pair of transaction types in the workload.
    // blocker_blocked_conflict_matrix[i][j] represents:
    //   - first index [i]: blocker transaction type
    //   - second index [j]: blocked transaction type
    std::vector<std::vector<double>> blocker_blocked_WR_conflict_matrix(txn_type_count, std::vector<double>(txn_type_count));
    for (size_t i = 0; i < txn_type_count; ++i) {
        for (size_t j = 0; j < txn_type_count; ++j) {
            blocker_blocked_WR_conflict_matrix[i][j] = ConflictProbEvaluator::Evaluate(
                *workload.kTxnTypes[i].kTxnType.kTxnDataAccessPattern, // blocker
                *workload.kTxnTypes[j].kTxnType.kTxnDataAccessPattern, // blocked
                db_size
            ).prob_wr;
        }
    }

    // 2. Calculate the number of transactions which have committed in each time interval.
    double prev_threshold = 0.0;
    for (double time_threshold : kWRTTThresholds) {
        double interval_length_WRTT = time_threshold - prev_threshold;
        double interval_length_ms = interval_length_WRTT * environment::kWRTTMs;

        std::vector<double> transactions_committed_in_interval = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(workload, interval_length_ms);

        double p_no_conflict_in_intervall = 1.0;

        for (size_t i = 0; i < txn_type_count; ++i) {
            // double p_no_conflict_in_intervall_i = std::pow(1 - blocker_blocked_WR_conflict_matrix)
        }
    }

    // TODO: transactions_committed_in_interval should be cached for each interval
    // then, the rest should be per txn type, as they each have different read stall times
}

}
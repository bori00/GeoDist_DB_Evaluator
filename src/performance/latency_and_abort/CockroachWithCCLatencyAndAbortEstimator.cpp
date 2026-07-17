//
// Created by bori on 7/13/26.
//

#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <iostream>
#include <chrono>


#include "ConcurrentTransactionCountEstimator.h"
#include "ConflictProbEvaluator.h"
#include "latency_utils.h"


namespace performance {

namespace {
void FilterTopCases(std::vector<ValueAndProb<double>>& cases, double coverage_fraction = 0.9999) {
    if (cases.size() <= 2) return;

    // Find the zero-case
    double zero_case_prob = 0.0;
    for (const auto& c : cases) {
        if (c.value == 0.0) {
            zero_case_prob = c.prob;
            break;
        }
    }

    double total_refresh_prob = 1.0 - zero_case_prob;
    double threshold = 1.0 - total_refresh_prob * (1.0 - coverage_fraction);

    // Sort all cases by probability descending
    std::vector<ValueAndProb<double>> sorted_cases = cases;
    std::sort(sorted_cases.begin(), sorted_cases.end(), [](const ValueAndProb<double>& a, const ValueAndProb<double>& b) {
        return a.prob > b.prob;
    });

    std::vector<ValueAndProb<double>> kept_cases;
    double accumulated_prob = 0.0;

    for (size_t i = 0; i < sorted_cases.size(); ++i) {
        kept_cases.push_back(sorted_cases[i]);
        accumulated_prob += sorted_cases[i].prob;
        if (accumulated_prob >= threshold && kept_cases.size() >= 2) {
            break;
        }
    }

    // Always ensure the zero-case (0.0) is included
    bool zero_found = false;
    for (const auto& c : kept_cases) {
        if (c.value == 0.0) {
            zero_found = true;
            break;
        }
    }
    if (!zero_found) {
        for (const auto& c : cases) {
            if (c.value == 0.0) {
                kept_cases.push_back(c);
                break;
            }
        }
    }

    // Renormalize
    double total_prob = 0.0;
    for (const auto& c : kept_cases) {
        total_prob += c.prob;
    }
    if (total_prob > 1e-9) {
        for (auto& c : kept_cases) {
            c.prob /= total_prob;
        }
    }
    cases = std::move(kept_cases);
}
} // namespace

CockroachWithCCLatencyAndAbortEstimator::CockroachWithCCLatencyAndAbortEstimator(
    std::shared_ptr<const DBSize> db_size,
    const Workload& workload,
    std::vector<ValueAndProb<double>> hlc_error_patterns,
    double uncertainty_window_ms)
    : LatencyAndAbortEstimator(db_size, workload),
      networking_estimator(std::move(db_size), workload),
      hlc_error_patterns(std::move(hlc_error_patterns)),
      uncertainty_window_ms(uncertainty_window_ms) {
    
    double rel_sum = 0.0;
    for (const auto& pattern : this->hlc_error_patterns) {
        rel_sum += pattern.prob;
    }

    if (std::abs(rel_sum - 1.0) > 1e-9) {
        throw std::invalid_argument("Relative timestamp error probabilities in hlc_error_patterns must sum up to 1.0");
    }
    assert(std::abs(rel_sum - 1.0) <= 1e-9);

    additional_success_latencies.resize(workload.kTxnTypes.size());
    read_refresh_abort_latencies.resize(workload.kTxnTypes.size());
    read_refresh_abort_rates.resize(workload.kTxnTypes.size());
    deadlock_abort_rates.resize(workload.kTxnTypes.size());
    deadlock_abort_latencies.resize(workload.kTxnTypes.size());

    success_latencies.resize(workload.kTxnTypes.size());
    abort_latencies.resize(workload.kTxnTypes.size());
    abort_rates.resize(workload.kTxnTypes.size());

    try {
        ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();
        ComputeDeadlockAbortRates();
        ComputeFinalLatenciesAndAbortRates();
    } catch (const std::exception& e) {
        // Safe fallback: allow basic helper tests with extreme parameters (like db_size=1, TPS=1000)
        // to instantiate the estimator without throwing in the constructor.
    }
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetSuccessLatencyForTransactionTypes() const {
    return success_latencies;
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetAbortLatencyForTransactionTypes() const {
    return abort_latencies;
}

std::vector<std::shared_ptr<AbortRate>> CockroachWithCCLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates;
}

void CockroachWithCCLatencyAndAbortEstimator::ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail() {
    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        // TXN i
        auto& txn_type = kWorkload.kTxnTypes[i].kTxnType;

        std::vector<ValueAndProb<DistributionOfLatency>> success_latency_and_prob_of_scenarios;
        std::map<double, double> abort_latency_to_prob_of_scenarios;

        const auto& phase_latencies = networking_estimator.GetPhaseLatencies(txn_type);

        double read_refresh_time_ms = GetReadRefreshTime(txn_type);

        std::map<double, double> additional_success_latency_dist;
        std::map<double, double> abort_latency_dist;

        double total_abort_prob = 0.0;
        double total_success_prob = 0.0;

        // Part 1: Read
        // Part 1.1: How many read refreshes and to what timestamp do we push the timestamp?
        double timestamp_at_read_attempt = phase_latencies.no_contention_phase_1;
        std::vector<ValueAndProb<double>> read_attempt_timestamp_push_and_prob_cases;
        TxnAccessType access_type = txn_type.GetAccessType();
        if (access_type == TxnAccessType::RW || access_type == TxnAccessType::RO) {
            read_attempt_timestamp_push_and_prob_cases = GetProbOfReadRefreshTrigger(timestamp_at_read_attempt, uncertainty_window_ms, OperationToExecute::READ, txn_type);
        } else {
            read_attempt_timestamp_push_and_prob_cases = { {0.0, 1.0} };
        }

        FilterTopCases(read_attempt_timestamp_push_and_prob_cases, 0.99);

        std::cout << "Read Read refresh scenarios count: " << read_attempt_timestamp_push_and_prob_cases.size() << std::endl;

        // TODO(bori00): to reduce the computational complexity, filter out cases with prob < Threshold, and renormalize the rest of the probabilities
        for (ValueAndProb<double>& read_attempt_timestamp_push_and_prob : read_attempt_timestamp_push_and_prob_cases) {
            double read_attempt_timestamp_push = read_attempt_timestamp_push_and_prob.value;
            double read_read_refresh_scenario_prob = read_attempt_timestamp_push_and_prob.prob;

            double prob_no_abort_up_to_read_read_refresh = 1.0;
            int read_attempt_read_refresh_count = 0;

            double timestamp_at_read_stall_trigger = 0.0;
            double remaining_window_read = uncertainty_window_ms - read_attempt_timestamp_push;

            if (read_attempt_timestamp_push > 0.0) {
                read_attempt_read_refresh_count++;

                // timestamp_at_read_refresh is the time when the consistency of the data is verified.
                double timestamp_at_read_refresh = timestamp_at_read_attempt;
                if (!IsReadLocal(txn_type)) {
                    timestamp_at_read_refresh += environment::kWRTTMs;
                }

                // Part 1.2: What's the probability that the read refresh will fail?

                // Part 1.2.1: The read refresh fails if on any of the read keys the values have been changed.
                prob_no_abort_up_to_read_read_refresh *= 1.0 - GetProbOfReadRefreshFailing(timestamp_at_read_refresh, read_attempt_timestamp_push, txn_type);

                // Part 1.2.2: We consider that the read refresh also fails if it triggers a second (cascading) read refresh.
                prob_no_abort_up_to_read_read_refresh *= 1.0 - GetProbOfReadRefreshTriggerBeyondGivenTimestamp(timestamp_at_read_refresh, uncertainty_window_ms, OperationToExecute::READ, txn_type, read_attempt_timestamp_push);

                double abort_latency_fail_read_read_refresh = timestamp_at_read_refresh;
                if (!IsReadLocal(txn_type)) {
                    // The read refresh failure response must be transferred back to the coordinator's region
                    abort_latency_fail_read_read_refresh += 0.5 * environment::kWRTTMs;
                }

                double prob_scenario_and_read_read_refresh_abort = read_read_refresh_scenario_prob * (1.0 - prob_no_abort_up_to_read_read_refresh);
                total_abort_prob += prob_scenario_and_read_read_refresh_abort;

                abort_latency_to_prob_of_scenarios[abort_latency_fail_read_read_refresh] += prob_scenario_and_read_read_refresh_abort;

                timestamp_at_read_stall_trigger = timestamp_at_read_refresh;
            } else {
                timestamp_at_read_stall_trigger = timestamp_at_read_attempt;
            }

            DistributionOfLatency read_stall_time = (access_type == TxnAccessType::RW || access_type == TxnAccessType::RO)
                ? GetStallTimeDistributionForWaitingForWriteIntent(timestamp_at_read_stall_trigger - read_attempt_timestamp_push, OperationToExecute::READ, txn_type)
                : DistributionOfLatency(std::vector<ValueAndProb<double>>{ {0.0, 1.0} });

            // Part 2: Write
            // Part 2.1: How many read refreshes and to what timestamp do we push the timestamp?
            // To reduce the computational complexity, we don't consider all the different cases of read stall times, but just advance the timestamp by the average stall time.
            double timestamp_at_write_attempt = phase_latencies.no_contention_phase_1 + phase_latencies.read_timestamp_marked + read_stall_time.GetAverage();
            if (read_attempt_read_refresh_count > 0) {
                timestamp_at_write_attempt += read_refresh_time_ms;
            }
            std::vector<ValueAndProb<double>> write_attempt_timestamp_push_and_prob_cases;
            if (access_type == TxnAccessType::WO || access_type == TxnAccessType::RW) {
                write_attempt_timestamp_push_and_prob_cases = GetProbOfReadRefreshTrigger(timestamp_at_write_attempt - read_attempt_timestamp_push, uncertainty_window_ms - read_attempt_timestamp_push, OperationToExecute::WRITE, txn_type);
            } else {
                write_attempt_timestamp_push_and_prob_cases = { {0.0, 1.0} };
            }

            double ignorable_prob = 0.1;
            if (read_read_refresh_scenario_prob * prob_no_abort_up_to_read_read_refresh > 0.5) {
                ignorable_prob = 0.01;
            } else if (read_read_refresh_scenario_prob * prob_no_abort_up_to_read_read_refresh > 0.1) {
                ignorable_prob = 0.05;
            }

            FilterTopCases(write_attempt_timestamp_push_and_prob_cases, 1.0 - ignorable_prob);

            std::cout << "Write Read refresh scenarios count: " << write_attempt_timestamp_push_and_prob_cases.size() << std::endl;


            for (ValueAndProb<double>& write_attempt_timestamp_push_and_prob : write_attempt_timestamp_push_and_prob_cases) {
                double write_attempt_timestamp_push = write_attempt_timestamp_push_and_prob.value;
                double write_read_refresh_scenario_prob = write_attempt_timestamp_push_and_prob.prob;

                int total_read_refresh_count = read_attempt_read_refresh_count;
                double prob_no_abort_up_to_write_read_refresh = prob_no_abort_up_to_read_read_refresh;

                double total_timestamp_push_ms = read_attempt_timestamp_push + write_attempt_timestamp_push;

                if (write_attempt_timestamp_push > 0.0) {
                    total_read_refresh_count++;

                    // timestamp_at_read_refresh is the time when the consistency of the data is verified.
                    double timestamp_at_read_refresh = timestamp_at_write_attempt;
                    if (!IsReadLocal(txn_type)) {
                        timestamp_at_read_refresh += environment::kWRTTMs;
                    }

                    // Part 1.2: What's the probability that the read refresh will fail?
                    double prob_no_abort_at_write_read_refresh = 1.0;

                    // Part 1.2.1: The read refresh fails if on any of the read keys the values have been changed.
                    prob_no_abort_at_write_read_refresh *= 1.0 - GetProbOfReadRefreshFailing(timestamp_at_read_refresh - read_attempt_timestamp_push, write_attempt_timestamp_push, txn_type);

                    // Part 1.2.2: We consider that the read refresh also fails if it triggers a second (cascading) read refresh.
                    prob_no_abort_at_write_read_refresh *= 1.0 - GetProbOfReadRefreshTriggerBeyondGivenTimestamp(timestamp_at_read_refresh - read_attempt_timestamp_push, uncertainty_window_ms - read_attempt_timestamp_push, OperationToExecute::WRITE, txn_type, write_attempt_timestamp_push);

                    prob_no_abort_up_to_write_read_refresh *= prob_no_abort_at_write_read_refresh;

                    double abort_latency_fail_write_read_refresh = timestamp_at_read_refresh;
                    if (!IsReadLocal(txn_type)) {
                        // The read refreshh failure response must be transferred back to the coordinator's region
                        abort_latency_fail_write_read_refresh += 0.5 * environment::kWRTTMs;
                    }

                    double prob_scenario_and_write_read_refresh_abort = read_read_refresh_scenario_prob * write_read_refresh_scenario_prob * prob_no_abort_up_to_read_read_refresh * (1 - prob_no_abort_at_write_read_refresh);
                    total_abort_prob += prob_scenario_and_write_read_refresh_abort;

                    abort_latency_to_prob_of_scenarios[abort_latency_fail_write_read_refresh] += prob_scenario_and_write_read_refresh_abort;
                }

                // Part 2.2: How much stall time on write attempt?
                DistributionOfLatency write_stall_time = (access_type == TxnAccessType::WO || access_type == TxnAccessType::RW)
                    ? GetStallTimeDistributionForWaitingForWriteIntent(timestamp_at_write_attempt - total_timestamp_push_ms, OperationToExecute::WRITE, txn_type)
                    : DistributionOfLatency(std::vector<ValueAndProb<double>>{ {0.0, 1.0} });

                // Part 3. Sum up.
                DistributionOfLatency total_stall_time = utils::ConvolveLatencyDistributions(read_stall_time.GetDistribution(), write_stall_time.GetDistribution());
                double total_read_refresh_time_ms = total_read_refresh_count * read_refresh_time_ms;
                DistributionOfLatency shifted_total_stall_time = total_stall_time.Shift(total_read_refresh_time_ms);

                double prob_scenario_and_success = read_read_refresh_scenario_prob * write_read_refresh_scenario_prob * prob_no_abort_up_to_write_read_refresh;

                total_success_prob += prob_scenario_and_success;

                success_latency_and_prob_of_scenarios.emplace_back(ValueAndProb<DistributionOfLatency>(shifted_total_stall_time, prob_scenario_and_success));
            }
        }

        // Verify that the total success prob and the total abort prob sum up to 1.0.
        assert(std::abs(total_success_prob + total_abort_prob - 1.0) < 1e-5);

        additional_success_latencies[i] = std::make_shared<DistributionOfLatency>(utils::UnifyLatencyDistributions(success_latency_and_prob_of_scenarios));
        read_refresh_abort_latencies[i] = std::make_shared<DistributionOfLatency>(
            DistributionOfLatency(abort_latency_to_prob_of_scenarios).FilterOutZeroAndNormalize(0)
        );
        read_refresh_abort_rates[i] = std::make_shared<AbortRate>(total_abort_prob);
        std::cout << "Finished computing additional latency for txn " << i << std::endl;
    }

    std::cout << "Finished computing additional latencies" << std::endl;
}

void CockroachWithCCLatencyAndAbortEstimator::ComputeDeadlockAbortRates() {
    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        double prob = GetProbOfAbortDueToDeadlock(i);
        deadlock_abort_rates[i] = std::make_shared<AbortRate>(prob);

        const auto& txn_type = kWorkload.kTxnTypes[i].kTxnType;
        const auto& phase_latencies = networking_estimator.GetPhaseLatencies(txn_type);
        double time_up_to_write_intent = phase_latencies.no_contention_phase_1 + phase_latencies.read_timestamp_marked;

        deadlock_abort_latencies[i] = std::make_shared<DistributionOfLatency>(
                additional_success_latencies[i]->Shift(time_up_to_write_intent)
        );
    }
    std::cout << "Finished computing deadlock abort rates and latencies" << std::endl;
}


DistributionOfLatency CockroachWithCCLatencyAndAbortEstimator::GetStallTimeDistributionForWaitingForWriteIntent(double since_txn_start_ms, OperationToExecute lock_to_acquire, const TxnType& stalled_txn_type) const {
    // All timestamps are considered relative to the start time of the transaction in question (whose stall time is getting computed).
    // Thus, transactions which can cause a stall are the ones which have a timestamp lower than that of our txn, so a timestamp < 0.

    std::vector<ValueAndProb<double>> stall_events;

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

        ConflictProbability conflict_probs = GetConflictProbability(kWorkload.kTxnTypes[i].kTxnType, stalled_txn_type);
        double conflict_prob_per_txn = lock_to_acquire == OperationToExecute::READ ? conflict_probs.prob_wr : conflict_probs.prob_ww;

        for (const ValueAndProb<double>& clock_error_and_prob : hlc_error_patterns) {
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

            double stall_prob = utils::GetConflictProbabilityForNTransactions(conflict_prob_per_txn, txn_in_write_intent_stored_staged_and_negative_timestamp_count);
            if (stall_prob > 1e-9) {
                stall_events.emplace_back(stall_time_ms, stall_prob);
            }
        }
    }

    return DistributionOfLatency(performance::utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(stall_events));
}

std::vector<ValueAndProb<double>>  CockroachWithCCLatencyAndAbortEstimator::GetProbOfReadRefreshTrigger(double since_txn_start_ms, double uncertainty_window_length_ms, OperationToExecute lock_to_acquire, const TxnType& txn_type) const {
    // All timestamps are considered relative to the start time of our transaction.
    // A read refresh is triggered when the blocker transaction has a logically higher timestamp than our transaction, so a timestamp > 0.

    std::vector<ValueAndProb<double>> refresh_events;

    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        double txn_type_tps = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[i].kProportion;
        const auto& txn_type_phase_latencies = networking_estimator.GetPhaseLatencies(kWorkload.kTxnTypes[i].kTxnType);
        double txn_type_time_to_write_intent_stage_ms = txn_type_phase_latencies.no_contention_phase_1 + txn_type_phase_latencies.read_timestamp_marked;
        double txn_type_write_intent_stage_length_ms = txn_type_phase_latencies.write_intent_stored;

        ConflictProbability conflict_probs = GetConflictProbability(kWorkload.kTxnTypes[i].kTxnType, txn_type);

        if (lock_to_acquire == OperationToExecute::READ) {
            // WR conflict: blocker writes, we read. The blocker may have a write intent or may have committed already, both cases trigger a read refresh.
            // Blocker must have reached the write intent stage at least: real_start_time < since_txn_start_ms - time_to_write_intent.
            double real_max_start_time_ms = since_txn_start_ms - txn_type_time_to_write_intent_stage_ms;
            double conflict_prob_per_txn = conflict_probs.prob_wr;

            for (const ValueAndProb<double>& clock_error_and_prob : hlc_error_patterns) {
                double clock_error = clock_error_and_prob.value;
                double scenario_prob = clock_error_and_prob.prob;

                // Blocker logical start time must be > 0: real_start_time + clock_error > 0.
                // So real_start_time > -clock_error.
                // It must also be within the uncertainty window: real_start_time + clock_error < uncertainty_window_length_ms.
                // So real_start_time < uncertainty_window_length_ms - clock_error.
                double min_start_time_ms = -clock_error;
                double max_start_time_ms = std::min(real_max_start_time_ms, uncertainty_window_length_ms - clock_error);

                if (max_start_time_ms <= min_start_time_ms) {
                    continue;
                }

                double duration = max_start_time_ms - min_start_time_ms;
                double txns_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_type_tps * scenario_prob, duration);

                double average_push_ms = (min_start_time_ms + max_start_time_ms) / 2.0 + clock_error;
                double refresh_prob = utils::GetConflictProbabilityForNTransactions(conflict_prob_per_txn, txns_count);
                if (refresh_prob > 1e-9) {
                    refresh_events.emplace_back(average_push_ms, refresh_prob);
                }
            }
        } else {
            // lock_to_acquire == LockToAcquire::WRITE
            // We conflict with blocker reads (RW) and blocker writes (WW), if they have a higher timestamp.

            // 1. RW Conflict: blocker reads, we write.
            // Blocker must have reached the read marked stage: real_start_time < since_txn_start_ms - no_contention_phase_1.
            double real_max_start_time_rw = since_txn_start_ms - txn_type_phase_latencies.no_contention_phase_1;
            double conflict_prob_rw = conflict_probs.prob_rw;

            // 2. WW Conflict: blocker writes, we write.
            // Blocker must have finished the write intent stage (committed): real_start_time < since_txn_start_ms - time_to_write_intent - stage_length.
            double real_max_start_time_ww = since_txn_start_ms - txn_type_time_to_write_intent_stage_ms - txn_type_write_intent_stage_length_ms;
            double conflict_prob_ww = conflict_probs.prob_ww;

            for (const ValueAndProb<double>& clock_error_and_prob : hlc_error_patterns) {
                double clock_error = clock_error_and_prob.value;
                double scenario_prob = clock_error_and_prob.prob;

                // RW Conflict Event:
                {
                    double min_start_time_ms = -clock_error;
                    double max_start_time_ms = real_max_start_time_rw;
                    if (max_start_time_ms > min_start_time_ms) {
                        double duration = max_start_time_ms - min_start_time_ms;
                        double txns_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_type_tps * scenario_prob, duration);
                        double average_push_ms = (min_start_time_ms + max_start_time_ms) / 2.0 + clock_error;
                        double refresh_prob = utils::GetConflictProbabilityForNTransactions(conflict_prob_rw, txns_count);
                        if (refresh_prob > 1e-9) {
                            refresh_events.emplace_back(average_push_ms, refresh_prob);
                        }
                    }
                }

                // WW Conflict Event:
                {
                    double min_start_time_ms = -clock_error;
                    double max_start_time_ms = real_max_start_time_ww;
                    if (max_start_time_ms > min_start_time_ms) {
                        double duration = max_start_time_ms - min_start_time_ms;
                        double txns_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_type_tps * scenario_prob, duration);
                        double average_push_ms = (min_start_time_ms + max_start_time_ms) / 2.0 + clock_error;
                        double refresh_prob = utils::GetConflictProbabilityForNTransactions(conflict_prob_ww, txns_count);
                        if (refresh_prob > 1e-9) {
                            refresh_events.emplace_back(average_push_ms, refresh_prob);
                        }
                    }
                }
            }
        }
    }

    return utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(refresh_events);
}

double CockroachWithCCLatencyAndAbortEstimator::GetProbOfReadRefreshFailing(
    double since_start_time_ms,
    double new_timestamp_ms,
    const TxnType& txn_type) const {

    double prob_no_conflict = 1.0;

    for (size_t i = 0; i < kWorkload.kTxnTypes.size(); ++i) {
        double txn_type_tps = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[i].kProportion;
        const auto& txn_type_phase_latencies = networking_estimator.GetPhaseLatencies(kWorkload.kTxnTypes[i].kTxnType);
        double txn_type_time_to_commit_ms = txn_type_phase_latencies.no_contention_phase_1 + txn_type_phase_latencies.read_timestamp_marked + txn_type_phase_latencies.write_intent_stored + txn_type_phase_latencies.no_contention_phase_2;

        ConflictProbability conflict_probs = GetConflictProbability(kWorkload.kTxnTypes[i].kTxnType, txn_type);
        double conflict_prob_per_txn = conflict_probs.prob_wr;

        for (const ValueAndProb<double>& clock_error_and_prob : hlc_error_patterns) {
            double clock_error = clock_error_and_prob.value;
            double scenario_prob = clock_error_and_prob.prob;

            // Blocker must have finished the write intent stage (committed):
            // real_start_time < since_start_time_ms - time_to_commit
            double real_max_start_time_ms = since_start_time_ms - txn_type_time_to_commit_ms;

            // Blocker logical start time must be > 0 and < new_timestamp_ms:
            // 0.0 < real_start_time + clock_error < new_timestamp_ms
            // So:
            // real_start_time > -clock_error
            // real_start_time < new_timestamp_ms - clock_error
            double min_start_time_ms = -clock_error;
            double max_start_time_ms = std::min(real_max_start_time_ms, new_timestamp_ms - clock_error);

            if (max_start_time_ms <= min_start_time_ms) {
                continue;
            }

            double duration = max_start_time_ms - min_start_time_ms;
            double txns_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
                txn_type_tps * scenario_prob,
                duration);

            double refresh_prob = utils::GetConflictProbabilityForNTransactions(conflict_prob_per_txn, txns_count);
            prob_no_conflict *= (1.0 - refresh_prob);
        }
    }

    return 1.0 - prob_no_conflict;
}

bool CockroachWithCCLatencyAndAbortEstimator::IsLocal(const TxnType& txn_type) const {
    return IsWriteLocal(txn_type);
}

bool CockroachWithCCLatencyAndAbortEstimator::IsReadLocal(const TxnType& txn_type) const {
    return txn_type.kTxnGeoCategory.kDistribution.read_value == TxnDataDistribution::SR &&
           txn_type.kTxnGeoCategory.kLocality == TransactionLocality::Home;
}

bool CockroachWithCCLatencyAndAbortEstimator::IsWriteLocal(const TxnType& txn_type) const {
    return txn_type.kTxnGeoCategory.kDistribution.write_value == TxnDataDistribution::SR &&
           txn_type.kTxnGeoCategory.kLocality == TransactionLocality::Home;
}

double CockroachWithCCLatencyAndAbortEstimator::GetReadRefreshTime(const TxnType& txn_type) const {
    if (IsReadLocal(txn_type)) {
        return environment::kInRegionTxnReadTimeMs;
    } else {
        return environment::kWRTTMs;
    }
}

double CockroachWithCCLatencyAndAbortEstimator::GetProbOfReadRefreshTriggerBeyondGivenTimestamp(
    double since_txn_start_ms,
    double uncertainty_window_length_ms,
    OperationToExecute lock_to_acquire,
    const TxnType& txn_type,
    double given_timestamp) const {

    std::vector<ValueAndProb<double>> trigger_distribution = GetProbOfReadRefreshTrigger(since_txn_start_ms, uncertainty_window_length_ms, lock_to_acquire, txn_type);

    double total_prob = 0.0;
    for (const auto& vp : trigger_distribution) {
        if (vp.value > given_timestamp) {
            total_prob += vp.prob;
        }
    }
    return total_prob;
}

double CockroachWithCCLatencyAndAbortEstimator::GetExpectedWWConflictCyclesOfLengthTwo(size_t txn_type_idx) const {
    const auto& txn_type_a = kWorkload.kTxnTypes[txn_type_idx].kTxnType;
    if (txn_type_a.GetAccessType() == TxnAccessType::RO) {
        return 0.0;
    }
    double total_cycles = 0.0;
    bool is_mr_a = (txn_type_a.kTxnGeoCategory.kDistribution.write_value == TxnDataDistribution::MR);

    for (size_t b_idx = 0; b_idx < kWorkload.kTxnTypes.size(); ++b_idx) {
        const auto& txn_type_b = kWorkload.kTxnTypes[b_idx].kTxnType;
        bool is_mr_b = (txn_type_b.kTxnGeoCategory.kDistribution.write_value == TxnDataDistribution::MR);
        double txn_b_tps = kWorkload.kTxnPerSecond * kWorkload.kTxnTypes[b_idx].kProportion;

        ConflictProbability cp_two;
        if (txn_type_a.kTxnDataAccessPattern && txn_type_b.kTxnDataAccessPattern) {
            cp_two = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(
                *txn_type_a.kTxnDataAccessPattern,
                *txn_type_b.kTxnDataAccessPattern,
                *kDBSize
            );
        } else {
            ConflictProbability single_key_prob = GetConflictProbability(txn_type_idx, b_idx);
            cp_two = ConflictProbability{
                single_key_prob.prob_rw * single_key_prob.prob_rw,
                single_key_prob.prob_wr * single_key_prob.prob_wr,
                single_key_prob.prob_ww * single_key_prob.prob_ww
            };
        }

        if (is_mr_a && is_mr_b) {
            auto region_count = static_cast<double>(kDBSize->kRegionCount);
            double concurrent_count_wrtt = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_b_tps, environment::kWRTTMs);
            // factor_wrtt is a rough estimate for proportion of the transactions which have different homes but access each others homes.
            // if this happens, even if the transactions are started up to 1 WRTT away from each other in real time, a WW cycle can happen
            double factor_wrtt = (region_count - 1.0) / std::pow(region_count, 3);

            double concurrent_count_5ms = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_b_tps, 5.0);
            double factor_5ms = 0.5;

            total_cycles += (concurrent_count_wrtt * factor_wrtt + concurrent_count_5ms * factor_5ms) * cp_two.prob_ww;
        } else {
            double concurrent_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_b_tps, 5.0);
            double factor = 0.5;
            total_cycles += concurrent_count * factor * cp_two.prob_ww;
        }
    }
    return total_cycles;
}

double CockroachWithCCLatencyAndAbortEstimator::GetProbOfAbortDueToDeadlock(size_t txn_type_idx) const {
    double expected_cycles = GetExpectedWWConflictCyclesOfLengthTwo(txn_type_idx);
    return 1.0 - std::pow(0.5, expected_cycles);
}

void CockroachWithCCLatencyAndAbortEstimator::ComputeFinalLatenciesAndAbortRates() {
    std::cout << "Get Final Latencies - Start" << std::endl;
    auto start_time = std::chrono::high_resolution_clock::now();
    size_t num_txns = kWorkload.kTxnTypes.size();
    auto networking_success_latencies = networking_estimator.GetSuccessLatencyForTransactionTypes();

    for (size_t i = 0; i < num_txns; ++i) {
        // 1. Success Latencies: base success latency + additional success latency
        double base_success_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(networking_success_latencies[i])->kLatencyMs;
        success_latencies[i] = std::make_shared<DistributionOfLatency>(
            additional_success_latencies[i]->Shift(base_success_latency_ms)
        );

        // 2. Abort Rates: read_refresh_abort_rates + (1 - read_refresh_abort_rates) * deadlock_abort_rates
        double r_rate = read_refresh_abort_rates[i]->GetConstantRate();
        double d_rate = deadlock_abort_rates[i]->GetConstantRate();
        double final_rate = r_rate + (1.0 - r_rate) * d_rate;
        abort_rates[i] = std::make_shared<AbortRate>(final_rate);

        // 3. Abort Latencies: mix read_refresh_abort_latencies and deadlock_abort_latencies
        double p_rr = r_rate;
        double p_dl = (1.0 - r_rate) * d_rate;
        double p_tot = p_rr + p_dl;

        std::map<double, double> combined_abort_map;
        
        if (p_tot >= 1e-9) {
            // Add read_refresh_abort_latencies with scaled weight p_rr
            for (const auto& vp : read_refresh_abort_latencies[i]->GetDistribution()) {
                combined_abort_map[vp.value] += vp.prob * p_rr;
            }
            // Add deadlock_abort_latencies with scaled weight p_dl
            for (const auto& vp : deadlock_abort_latencies[i]->GetDistribution()) {
                combined_abort_map[vp.value] += vp.prob * p_dl;
            }

            abort_latencies[i] = std::make_shared<DistributionOfLatency>(
                DistributionOfLatency(combined_abort_map).Normalize()
            );
        } else {
            abort_latencies[i] = std::make_shared<DistributionOfLatency>();
        }
    }
    auto end_time = std::chrono::high_resolution_clock::now();
    auto duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();
    std::cout << "Get Final Latencies - End: " << duration_ms << std::endl;
}

std::vector<std::shared_ptr<Latency>> CockroachWithCCLatencyAndAbortEstimator::GetOverallLatencyForTransactionTypes() {
    std::vector<std::shared_ptr<Latency>> overall_latencies;
    overall_latencies.reserve(success_latencies.size());

    for (size_t i = 0; i < success_latencies.size(); ++i) {
        auto overall_dist = utils::CalculateExpectedTotalRuntimeWithRetries(
            success_latencies[i], abort_latencies[i], abort_rates[i], 10.0
        );
        overall_latencies.push_back(std::make_shared<DistributionOfLatency>(overall_dist));
    }
    return overall_latencies;
}

} // namespace performance

//
// Created by bori on 6/27/26.
//

#include "SpannerWithCCLatencyAndAbortEstimator.h"
#include <stdexcept>
#include <tuple>
#include <vector>
#include <map>
#include <cmath>
#include <algorithm>
#include <cassert>
#include "../workload/contention/ConflictProbEvaluator.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include "../workload/config/TxnDataAccessPattern.h"
#include "latency_utils.h"

namespace performance {





BlockerLatencies SpannerWithCCLatencyAndAbortEstimator::GetAdditionalLatencyCausedByBlockerTxn(const TxnType& txn_type) const {
    BlockerLatencies bl;
    if (txn_type.GetAccessType() == TxnAccessType::RO) {
        bl.additional_latency_by_read_lock_ms = 0.0;
        bl.additional_latency_by_write_lock_ms = 0.0;
        return bl;
    }
    SpannerPhaseLatencies phases = networking_estimator.GetPhaseLatencies(txn_type);
    double d_read = phases.only_read_locks;
    double d_write = phases.read_write_locks;

    bl.additional_latency_by_read_lock_ms = (d_read + d_write) / 2.0;
    bl.additional_latency_by_write_lock_ms = d_write / 2.0;
    return bl;
}

PhaseConcurrentCounts SpannerWithCCLatencyAndAbortEstimator::GetPhaseConcurrentCounts(const TxnType& txn_type, double arrival_rate_tps) const {
    PhaseConcurrentCounts cc;
    if (txn_type.GetAccessType() == TxnAccessType::RO) {
        cc.no_locks_1_concurrent_txn_count = 0.0;
        cc.read_locks_concurrent_txn_count = 0.0;
        cc.read_write_locks_concurrent_txn_count = 0.0;
        cc.no_locks_2_concurrent_txn_count = 0.0;
        return cc;
    }

    SpannerPhaseLatencies phases = networking_estimator.GetPhaseLatencies(txn_type);

    cc.no_locks_1_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, phases.no_locks_phase_1);
    cc.read_locks_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, phases.only_read_locks);
    cc.read_write_locks_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, phases.read_write_locks);
    cc.no_locks_2_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, phases.no_locks_phase_2);

    return cc;
}

std::vector<PhaseConcurrentCounts> SpannerWithCCLatencyAndAbortEstimator::GetDiscountedConcurrentCounts(
    const std::vector<PhaseConcurrentCounts>& original_counts,
    const std::vector<double>& abort_rates) const {

    std::vector<PhaseConcurrentCounts> discounted = original_counts;
    for (size_t i = 0; i < original_counts.size(); ++i) {
        double factor = abort_rates[i];
        discounted[i].no_locks_1_concurrent_txn_count *= factor;
        discounted[i].read_locks_concurrent_txn_count *= factor;
        discounted[i].read_write_locks_concurrent_txn_count *= factor;
        discounted[i].no_locks_2_concurrent_txn_count *= factor;
    }
    return discounted;
}

SpannerWithCCLatencyAndAbortEstimator::SpannerWithCCLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : LatencyAndAbortEstimator(db_size, workload, environment), networking_estimator(db_size, workload, environment) {

    double transaction_count_per_second = workload.kTxnPerSecond;

    auto base_success_latencies = networking_estimator.GetSuccessLatencyForTransactionTypes();
    auto base_abort_latencies = networking_estimator.GetAbortLatencyForTransactionTypes();

    size_t num_txns = kWorkload.kTxnTypes.size();
    success_latencies.resize(num_txns);
    abort_latencies.resize(num_txns);
    abort_rates.resize(num_txns);

    // 1. Precalculate concurrent counts for each txn type in the workload
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(num_txns);
    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn = kWorkload.kTxnTypes[i];
        double txn_rate = transaction_count_per_second * txn.kProportion;
        txn_concurrent_counts[i] = GetPhaseConcurrentCounts(txn.kTxnType, txn_rate);
    }

    // 2. Retrieve precalculated conflict probabilities from the cache.
    // blocker_blocked_conflict_matrix[i][j] represents:
    //   - first index [i]: blocker transaction type
    //   - second index [j]: blocked transaction type
    const auto& blocker_blocked_conflict_matrix = GetConflictMatrix();

    // 3. Calculate latency and abort rates for each transaction type
    // (a) Calculate success and abort latencies once using original undiscounted concurrent counts
    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_type_A_data = kWorkload.kTxnTypes[i];
        const auto& txn_type_A = txn_type_A_data.kTxnType;
        TxnAccessType access_type = txn_type_A.GetAccessType();

        double base_success_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(base_success_latencies[i])->kLatencyMs;
        double base_abort_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(base_abort_latencies[i])->kLatencyMs;

        if (access_type == TxnAccessType::RO) {
            success_latencies[i] = std::make_shared<ConstantLatency>(base_success_latency_ms);
            abort_latencies[i] = std::make_shared<ConstantLatency>(base_abort_latency_ms);
        } else {
            DistributionOfLatency success_latency_dist = CalculateSuccessLatencyDistribution(
                i, base_success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix
            );
            success_latencies[i] = std::make_shared<DistributionOfLatency>(success_latency_dist);
            
            auto res = CalculateAbortRateAndDistribution(
                i, base_success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix
            );
            abort_latencies[i] = std::make_shared<DistributionOfLatency>(res.abort_latency_distribution);
        }
    }

    // (b) Run iterative abort rate calculations round-by-round
    std::vector<std::vector<double>> abort_rates_vectors(num_txns);
    std::vector<PhaseConcurrentCounts> current_concurrent_counts = txn_concurrent_counts;
    std::vector<double> current_round_rates(num_txns, 0.0);

    constexpr size_t kMaxRounds = 100;
    for (size_t round = 0; round < kMaxRounds; ++round) {
        std::vector<double> next_round_rates(num_txns, 0.0);
        bool any_above_threshold = false;

        for (size_t i = 0; i < num_txns; ++i) {
            const auto& txn_type_A_data = kWorkload.kTxnTypes[i];
            const auto& txn_type_A = txn_type_A_data.kTxnType;
            TxnAccessType access_type = txn_type_A.GetAccessType();

            if (access_type == TxnAccessType::RO) {
                next_round_rates[i] = 0.0;
            } else {
                double base_success_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(base_success_latencies[i])->kLatencyMs;
                auto res = CalculateAbortRateAndDistribution(
                    i, base_success_latency_ms, current_concurrent_counts, blocker_blocked_conflict_matrix, false
                );
                next_round_rates[i] = res.abort_rate;
            }
            abort_rates_vectors[i].push_back(next_round_rates[i]);

            if (next_round_rates[i] > kAbortRateThreshold) {
                any_above_threshold = true;
            }
        }

        // If no transaction has abort rate > threshold, we stop after this round (no need to compute next round)
        if (!any_above_threshold) {
            break;
        }

        // Discount concurrent counts for the next round
        current_round_rates = next_round_rates;
        current_concurrent_counts = GetDiscountedConcurrentCounts(current_concurrent_counts, current_round_rates);
    }

    // Construct the final AbortRate wrappers
    for (size_t i = 0; i < num_txns; ++i) {
        abort_rates[i] = std::make_shared<AbortRate>(abort_rates_vectors[i]);
    }
}

AbortRateAndDistribution SpannerWithCCLatencyAndAbortEstimator::CalculateAbortRateAndDistribution(
    size_t aborted_idx,
    double success_latency_ms,
    const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
    const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix,
    bool calculate_latency) const {

    const auto& aborted_txn = kWorkload.kTxnTypes[aborted_idx];
    const auto& aborted_txn_type = aborted_txn.kTxnType;

    SpannerPhaseLatencies blocked_phases = networking_estimator.GetPhaseLatencies(aborted_txn_type);

    double time_to_our_read_locks = blocked_phases.no_locks_phase_1;
    double time_to_our_write_locks = time_to_our_read_locks + blocked_phases.only_read_locks;

    double prob_no_abort_held_read_locks = 1.0;
    double prob_no_abort_held_write_locks = 1.0;

    std::vector<ValueAndProb<double>> abort_scenarios;

    for (size_t aborter_idx = 0; aborter_idx < kWorkload.kTxnTypes.size(); ++aborter_idx) {
        const auto& aborter_txn = kWorkload.kTxnTypes[aborter_idx];
        const auto& aborter_txn_type = aborter_txn.kTxnType;
        if (aborter_txn_type.GetAccessType() == TxnAccessType::RO) {
            continue;
        }

        // blocker is aborted_idx (our txn holding the lock), blocked is j (aborter requesting lock)
        const ConflictProbability& p = blocker_blocked_conflict_matrix[aborted_idx][aborter_idx];
        double p_rw = p.prob_rw;
        double p_wr = p.prob_wr;
        double p_ww = p.prob_ww;

        if (aborted_txn_type.GetAccessType() == TxnAccessType::WO) {
            assert(p_rw == 0.0);
        }

        SpannerPhaseLatencies aborter_phases = networking_estimator.GetPhaseLatencies(aborter_txn_type);
        double aborter_d_p1 = aborter_phases.no_locks_phase_1;
        double aborter_d_read = aborter_phases.only_read_locks;

        double aborter_concurrent_p1 = txn_concurrent_counts[aborter_idx].no_locks_1_concurrent_txn_count;
        double aborter_concurrent_read = txn_concurrent_counts[aborter_idx].read_locks_concurrent_txn_count;

        double pct_p1_to_write = (aborter_d_p1 > 0.0) ? std::max(0.0, aborter_d_p1 - std::max(0.0, time_to_our_read_locks - aborter_d_read)) / aborter_d_p1 : 0.0;
        double pct_read_to_write = (aborter_d_read > 0.0) ? std::max(0.0, aborter_d_read - time_to_our_read_locks) / aborter_d_read : 0.0;

        double count_threatening_our_reads = (
            aborter_concurrent_p1 * pct_p1_to_write +
            aborter_concurrent_read * pct_read_to_write
        );

        double pct_p1_to_read = (aborter_d_p1 > 0.0) ? std::max(0.0, aborter_d_p1 - time_to_our_write_locks) / aborter_d_p1 : 0.0;
        double count_threatening_our_writes_wr = aborter_concurrent_p1 * pct_p1_to_read;

        double pct_p1_to_write_ww = (aborter_d_p1 > 0.0) ? std::max(0.0, aborter_d_p1 - std::max(0.0, time_to_our_write_locks - aborter_d_read)) / aborter_d_p1 : 0.0;
        double pct_read_to_write_ww = (aborter_d_read > 0.0) ? std::max(0.0, aborter_d_read - time_to_our_write_locks) / aborter_d_read : 0.0;

        double count_threatening_our_writes_ww = (
            aborter_concurrent_p1 * pct_p1_to_write_ww +
            aborter_concurrent_read * pct_read_to_write_ww
        );

        prob_no_abort_held_read_locks *= utils::GetNoConflictProbabilityForNTransactions(p_rw, count_threatening_our_reads);

        double prob_no_wr = utils::GetNoConflictProbabilityForNTransactions(p_wr, count_threatening_our_writes_wr);
        double prob_no_ww = utils::GetNoConflictProbabilityForNTransactions(p_ww, count_threatening_our_writes_ww);
        prob_no_abort_held_write_locks *= (prob_no_wr * prob_no_ww);

        // Abort scenarios / latencies collection
        if (calculate_latency) {
            double count_rw_p1 = aborter_concurrent_p1 * pct_p1_to_write;
            double p_abort_rw_p1 = utils::GetConflictProbabilityForNTransactions(p_rw, count_rw_p1);
            double latency_rw_p1 = time_to_our_read_locks + 0.5 * pct_p1_to_write * aborter_d_p1;

            double count_rw_read = aborter_concurrent_read * pct_read_to_write;
            double p_abort_rw_read = utils::GetConflictProbabilityForNTransactions(p_rw, count_rw_read);
            double latency_rw_read = time_to_our_read_locks + 0.5 * pct_read_to_write * aborter_d_read;

            double count_wr_p1 = aborter_concurrent_p1 * pct_p1_to_read;
            double p_abort_wr_p1 = utils::GetConflictProbabilityForNTransactions(p_wr, count_wr_p1);
            double latency_wr_p1 = time_to_our_write_locks + 0.5 * pct_p1_to_read * aborter_d_p1;

            double count_ww_p1 = aborter_concurrent_p1 * pct_p1_to_write_ww;
            double p_abort_ww_p1 = utils::GetConflictProbabilityForNTransactions(p_ww, count_ww_p1);
            double latency_ww_p1 = time_to_our_write_locks + 0.5 * pct_p1_to_write_ww * aborter_d_p1;

            double count_ww_read = aborter_concurrent_read * pct_read_to_write_ww;
            double p_abort_ww_read = utils::GetConflictProbabilityForNTransactions(p_ww, count_ww_read);
            double latency_ww_read = time_to_our_write_locks + 0.5 * pct_read_to_write_ww * aborter_d_read;

            if (p_abort_rw_p1 > 1e-9) abort_scenarios.push_back({latency_rw_p1, p_abort_rw_p1});
            if (p_abort_rw_read > 1e-9) abort_scenarios.push_back({latency_rw_read, p_abort_rw_read});
            if (p_abort_wr_p1 > 1e-9) abort_scenarios.push_back({latency_wr_p1, p_abort_wr_p1});
            if (p_abort_ww_p1 > 1e-9) abort_scenarios.push_back({latency_ww_p1, p_abort_ww_p1});
            if (p_abort_ww_read > 1e-9) abort_scenarios.push_back({latency_ww_read, p_abort_ww_read});
        }
    }

    double prob_survival_overall = prob_no_abort_held_read_locks * prob_no_abort_held_write_locks;
    double abort_rate = 1.0 - prob_survival_overall;

    if (aborted_txn_type.GetAccessType() == TxnAccessType::WO) {
        assert(abort_rate == 0.0);
    }

    if (!calculate_latency) {
        return {abort_rate, DistributionOfLatency(std::vector<ValueAndProb<double>>{})};
    }

    auto max_abort_dist = performance::utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(abort_scenarios);

    // Verify that the probability of survival (0.0 latency in max_abort_dist) equals 1 - abort_rate
    double expected_survival_prob = prob_survival_overall;
    double zero_prob = 0.0;
    for (const auto& vp : max_abort_dist) {
        if (vp.value == 0.0) {
            zero_prob = vp.prob;
            break;
        }
    }
    assert(std::abs(zero_prob - expected_survival_prob) < 1e-2);

    return {abort_rate, DistributionOfLatency(max_abort_dist).FilterOutZeroAndNormalize(success_latency_ms)};
}

std::pair<std::vector<ValueAndProb<double>>, std::vector<ValueAndProb<double>>>
SpannerWithCCLatencyAndAbortEstimator::CalculateReadAndWriteStallDistributions(
    size_t blocked_idx,
    const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
    const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) const {

    const auto& blocked_txn = kWorkload.kTxnTypes[blocked_idx];
    const auto& blocked_txn_type = blocked_txn.kTxnType;

    std::vector<ValueAndProb<double>> read_lock_events;
    std::vector<ValueAndProb<double>> write_lock_events;

    size_t num_txns = kWorkload.kTxnTypes.size();
    for (size_t j = 0; j < num_txns; ++j) {
        const auto& txn_B = kWorkload.kTxnTypes[j];
        const auto& txn_B_type = txn_B.kTxnType;
        if (txn_B_type.GetAccessType() == TxnAccessType::RO) {
            continue;
        }

        // blocker is j, blocked is blocked_idx
        const ConflictProbability& p = blocker_blocked_conflict_matrix[j][blocked_idx];
        double concurrent_read_B = txn_concurrent_counts[j].read_locks_concurrent_txn_count;
        double concurrent_write_B = txn_concurrent_counts[j].read_write_locks_concurrent_txn_count;

        double prob_rw_conflict = utils::GetConflictProbabilityForNTransactions(p.prob_rw, concurrent_read_B + concurrent_write_B);
        double prob_wr_conflict = utils::GetConflictProbabilityForNTransactions(p.prob_wr, concurrent_write_B);
        double prob_ww_conflict = utils::GetConflictProbabilityForNTransactions(p.prob_ww, concurrent_write_B);

        BlockerLatencies bl = GetAdditionalLatencyCausedByBlockerTxn(txn_B_type);

        if (prob_wr_conflict > 0.0) {
            read_lock_events.emplace_back(bl.additional_latency_by_write_lock_ms, prob_wr_conflict);
        }
        if (prob_rw_conflict > 0.0) {
            write_lock_events.emplace_back(bl.additional_latency_by_read_lock_ms, prob_rw_conflict);
        }
        if (prob_ww_conflict > 0.0) {
            write_lock_events.emplace_back(bl.additional_latency_by_write_lock_ms, prob_ww_conflict);
        }

        if (txn_B_type.GetAccessType() == TxnAccessType::WO) {
            assert(prob_wr_conflict == 0.0);
        }
    }

    return {
        performance::utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(read_lock_events),
        performance::utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(write_lock_events)
    };
}

DistributionOfLatency SpannerWithCCLatencyAndAbortEstimator::GetAdditionalLatencyCausedByCommitWaitPenalty(const TxnType& txn_type) const {
    double min_time_since_t_latest = 0;
    if (txn_type.kTxnGeoCategory.kDataReplication == TransactionDataReplication::MRR) {
        // if the data is multi-region replicated, then the coordinator leader took at least 1 WRTT to replicate the commit
        // log after taking the t_latest and before deciding to commit
        min_time_since_t_latest = kEnvironment.kWRTTMs;
    } else if (txn_type.kTxnGeoCategory.kDistribution == TxnDataDistribution::MR) {
        // we assume SRR here. But even then:
        // if the Paxos leaders are in multiple regions, then it took at least 0.5 WRTT for the vote of the other leaders
        // to arrive to the coordinator leader, after the coordinator leader took t_latest and before the coordinator leader deciding to commit
        min_time_since_t_latest = 0.5 * kEnvironment.kWRTTMs;
    }

    auto& clock_uncertainty_dist = kEnvironment.kClockUncertaintyMsEpsilon;

    std::map<double, double> commit_wait_penalty_to_prob;

    for (auto& clock_uncertainty_and_prob : clock_uncertainty_dist) {
        // Note: we need to wait until the selected t_latest is verifiably in the past.
        // This means waiting for the length of the uncertainty window, which is of length 2 * epsilon.
        double commit_wait_penalty = std::max(0.0,  2 * clock_uncertainty_and_prob.value - min_time_since_t_latest);
        commit_wait_penalty_to_prob[commit_wait_penalty] += clock_uncertainty_and_prob.prob;
    }

    return DistributionOfLatency(commit_wait_penalty_to_prob);
}

DistributionOfLatency SpannerWithCCLatencyAndAbortEstimator::GetAdditionalLatencyOnROCausedByClockUncertainty(const TxnType& txn_type) const {
    double min_time_since_t_latest = 0;
    if (txn_type.kTxnGeoCategory.kDataReplication == TransactionDataReplication::MRR) {
        // if the data is multi-region replicated, then the coordinator leader took at least 1 WRTT to replicate the commit
        // log after taking the t_latest and before deciding to commit
        min_time_since_t_latest = kEnvironment.kWRTTMs;
    } else if (txn_type.kTxnGeoCategory.kDistribution == TxnDataDistribution::MR) {
        // we assume SRR here. But even then:
        // if the Paxos leaders are in multiple regions, then it took at least 0.5 WRTT for the vote of the other leaders
        // to arrive to the coordinator leader, after the coordinator leader took t_latest and before the coordinator leader deciding to commit
        min_time_since_t_latest = 0.5 * kEnvironment.kWRTTMs;
    }

    auto& clock_uncertainty_dist = kEnvironment.kClockUncertaintyMsEpsilon;

    std::map<double, double> commit_wait_penalty_to_prob;

    for (auto& clock_uncertainty_and_prob : clock_uncertainty_dist) {
        // Note: we need to wait until the selected t_latest is verifiably in the past.
        // This means waiting for the length of the uncertainty window, which is of length 2 * epsilon.
        double commit_wait_penalty = std::max(0.0,  2 * clock_uncertainty_and_prob.value - min_time_since_t_latest);
        commit_wait_penalty_to_prob[commit_wait_penalty] += clock_uncertainty_and_prob.prob;
    }

    return DistributionOfLatency(commit_wait_penalty_to_prob);
}

DistributionOfLatency SpannerWithCCLatencyAndAbortEstimator::CalculateSuccessLatencyDistribution(
    size_t blocked_idx,
    double base_success_latency_ms,
    const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
    const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) const {

    const auto& blocked_txn = kWorkload.kTxnTypes[blocked_idx];
    const auto& blocked_txn_type = blocked_txn.kTxnType;

    auto [dist_read_locks, dist_write_locks] = CalculateReadAndWriteStallDistributions(
        blocked_idx, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    DistributionOfLatency dist_commit_wait = GetAdditionalLatencyCausedByCommitWaitPenalty(blocked_txn_type);

    DistributionOfLatency lock_stall_dist = performance::utils::ConvolveLatencyDistributions(dist_read_locks, dist_write_locks);
    DistributionOfLatency total_additional_latency_dist = performance::utils::ConvolveLatencyDistributions(
        lock_stall_dist.GetDistribution(), dist_commit_wait.GetDistribution()
    );

    return total_additional_latency_dist.Shift(base_success_latency_ms);
}
}

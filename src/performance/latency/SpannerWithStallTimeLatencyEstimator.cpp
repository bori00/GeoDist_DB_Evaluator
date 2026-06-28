//
// Created by bori on 6/27/26.
//

#include "SpannerWithStallTimeLatencyEstimator.h"
#include <stdexcept>
#include <tuple>
#include <vector>
#include <map>
#include <cmath>
#include <algorithm>
#include "../workload/contention/ConflictProbEvaluator.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include "../workload/config/TxnDataAccessPattern.h"

namespace performance {

std::vector<ValueAndProb<double>> SpannerWithStallTimeLatencyEstimator::CalculateMaxLatencyDistribution(const std::vector<ValueAndProb<double>>& events) {
    std::map<double, std::vector<double>, std::greater<double>> grouped_events;
    for (const auto& ev : events) {
        grouped_events[ev.value].push_back(ev.prob);
    }

    std::vector<ValueAndProb<double>> distribution;
    double cumulative_prob_no_higher_conflicts = 1.0;

    for (const auto& pair : grouped_events) {
        double latency = pair.first;
        const auto& probs = pair.second;

        double prob_none_events_at_this_latency = 1.0;
        for (double p : probs) {
            prob_none_events_at_this_latency *= (1.0 - p);
        }

        double prob_at_least_one = 1.0 - prob_none_events_at_this_latency;
        double prob_max_latency_is_this = cumulative_prob_no_higher_conflicts * prob_at_least_one;
        
        distribution.emplace_back(latency, prob_max_latency_is_this);

        cumulative_prob_no_higher_conflicts *= prob_none_events_at_this_latency;
    }

    bool zero_found = false;
    for (auto& vp : distribution) {
        if (vp.value == 0.0) {
            vp.prob += cumulative_prob_no_higher_conflicts;
            zero_found = true;
            break;
        }
    }
    if (!zero_found) {
        distribution.emplace_back(0.0, cumulative_prob_no_higher_conflicts);
    }

    return distribution;
}

DistributionOfLatency SpannerWithStallTimeLatencyEstimator::ConvolveLatencyDistributions(
    const std::vector<ValueAndProb<double>>& dist_read_locks,
    const std::vector<ValueAndProb<double>>& dist_write_locks) {

    std::map<double, double> total_add_dist;
    for (const auto& r_vp : dist_read_locks) {
        double r_lat = r_vp.value;
        double r_prob = r_vp.prob;
        for (const auto& w_vp : dist_write_locks) {
            double w_lat = w_vp.value;
            double w_prob = w_vp.prob;

            double total_lat = r_lat + w_lat;
            double total_prob = r_prob * w_prob;
            total_add_dist[total_lat] += total_prob;
        }
    }

    std::vector<ValueAndProb<double>> values_and_probs;
    for (const auto& pair : total_add_dist) {
        values_and_probs.emplace_back(pair.first * environment::kWRTTMs, pair.second);
    }
    return DistributionOfLatency(values_and_probs);
}

BlockerLatencies SpannerWithStallTimeLatencyEstimator::GetAdditionalLatencyCausedByBlockerTxn(const TxnType& txn_type) const {
    BlockerLatencies bl;
    if (txn_type.kTxnDataAccessPattern->kAccessType == TxnAccessType::RO) {
        bl.additional_latency_by_read_lock = 0.0;
        bl.additional_latency_by_write_lock = 0.0;
        return bl;
    }
    SpannerGeoKey key{
        txn_type.kTxnGeoCategory.kDataReplication,
        txn_type.kTxnGeoCategory.kDistribution,
        txn_type.kTxnGeoCategory.kLocality
    };
    auto it = kSpannerPhaseLatenciesMap.find(key);
    if (it == kSpannerPhaseLatenciesMap.end()) {
        throw std::invalid_argument("Unknown transaction category combination");
    }
    double d_read = it->second.only_read_locks;
    double d_write = it->second.read_write_locks;

    bl.additional_latency_by_read_lock = (d_read + d_write) / 2.0;
    bl.additional_latency_by_write_lock = d_write / 2.0;
    return bl;
}

PhaseConcurrentCounts SpannerWithStallTimeLatencyEstimator::GetPhaseConcurrentCounts(const TxnType& txn_type, double arrival_rate_tps) {
    PhaseConcurrentCounts cc;
    if (txn_type.kTxnDataAccessPattern->kAccessType == TxnAccessType::RO) {
        cc.no_locks_1_concurrent_txn_count = 0.0;
        cc.read_locks_concurrent_txn_count = 0.0;
        cc.read_write_locks_concurrent_txn_count = 0.0;
        cc.no_locks_2_concurrent_txn_count = 0.0;
        return cc;
    }
    SpannerGeoKey key{
        txn_type.kTxnGeoCategory.kDataReplication,
        txn_type.kTxnGeoCategory.kDistribution,
        txn_type.kTxnGeoCategory.kLocality
    };
    auto it = kSpannerPhaseLatenciesMap.find(key);
    if (it == kSpannerPhaseLatenciesMap.end()) {
        throw std::invalid_argument("Unknown transaction category combination");
    }

    cc.no_locks_1_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, it->second.no_locks_phase_1 * environment::kWRTTMs);
    cc.read_locks_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, it->second.only_read_locks * environment::kWRTTMs);
    cc.read_write_locks_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, it->second.read_write_locks * environment::kWRTTMs);
    cc.no_locks_2_concurrent_txn_count = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(
        arrival_rate_tps, it->second.no_locks_phase_2 * environment::kWRTTMs);

    return cc;
}

SpannerWithStallTimeLatencyEstimator::SpannerWithStallTimeLatencyEstimator(const DBSize& db_size, const Workload& workload)
    : LatencyEstimator(db_size, workload) {

    double transaction_count_per_second = workload.kTxnPerSecond;

    SpannerNetworkingOnlyLatencyEstimator networking_estimator(db_size, workload);
    auto base_success_latencies = networking_estimator.GetSuccessLatencyForTransactionTypes();
    auto base_abort_latencies = networking_estimator.GetAbortLatencyForTransactionTypes();

    size_t num_txns = kWorkload.kTxnTypes.size();
    success_latencies.resize(num_txns);
    abort_latencies.resize(num_txns);
    abort_probabilities.resize(num_txns);

    // 1. Precalculate concurrent counts for each txn type in the workload
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(num_txns);
    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn = kWorkload.kTxnTypes[i];
        double txn_rate = transaction_count_per_second * txn.kProportion;
        txn_concurrent_counts[i] = GetPhaseConcurrentCounts(txn.kTxnType, txn_rate);
    }

    // 2. Precalculate conflict probabilities between each pair of transaction types in the workload.
    // blocker_blocked_conflict_matrix[i][j] represents:
    //   - first index [i]: blocker transaction type
    //   - second index [j]: blocked transaction type
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(num_txns, std::vector<ConflictProbability>(num_txns));
    for (size_t i = 0; i < num_txns; ++i) {
        for (size_t j = 0; j < num_txns; ++j) {
            blocker_blocked_conflict_matrix[i][j] = ConflictProbEvaluator::Evaluate(
                *kWorkload.kTxnTypes[i].kTxnType.kTxnDataAccessPattern, // blocker
                *kWorkload.kTxnTypes[j].kTxnType.kTxnDataAccessPattern, // blocked
                db_size
            );
        }
    }

    // 3. Calculate latency and abort rates for each transaction type
    for (size_t i = 0; i < num_txns; ++i) {
        const auto& txn_type_A_data = kWorkload.kTxnTypes[i];
        const auto& txn_type_A = txn_type_A_data.kTxnType;
        TxnAccessType access_type = txn_type_A.kTxnDataAccessPattern->kAccessType;

        double base_success_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(base_success_latencies[i])->kLatencyMs;
        double base_abort_latency_ms = std::dynamic_pointer_cast<ConstantLatency>(base_abort_latencies[i])->kLatencyMs;

        if (access_type == TxnAccessType::RO) {
            success_latencies[i] = std::make_shared<ConstantLatency>(base_success_latency_ms);
            abort_latencies[i] = std::make_shared<ConstantLatency>(base_abort_latency_ms);
            abort_probabilities[i] = 0.0;
        } else {
            DistributionOfLatency success_latency_dist = CalculateSuccessLatencyDistribution(
                i, base_success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix
            );
            success_latencies[i] = std::make_shared<DistributionOfLatency>(success_latency_dist);
            abort_latencies[i] = success_latencies[i];
            abort_probabilities[i] = CalculateAbortRate(i, txn_concurrent_counts, blocker_blocked_conflict_matrix);
        }
    }
}

double SpannerWithStallTimeLatencyEstimator::CalculateAbortRate(
    size_t aborted_idx,
    const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
    const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) const {

    const auto& blocked_txn = kWorkload.kTxnTypes[aborted_idx];
    const auto& blocked_txn_type = blocked_txn.kTxnType;

    SpannerGeoKey blocked_key{
        blocked_txn_type.kTxnGeoCategory.kDataReplication,
        blocked_txn_type.kTxnGeoCategory.kDistribution,
        blocked_txn_type.kTxnGeoCategory.kLocality
    };
    auto blocked_it = kSpannerPhaseLatenciesMap.find(blocked_key);
    if (blocked_it == kSpannerPhaseLatenciesMap.end()) {
        throw std::invalid_argument("Unknown transaction category combination");
    }

    double time_to_our_read_locks = blocked_it->second.no_locks_phase_1;
    double time_to_our_write_locks = time_to_our_read_locks + blocked_it->second.only_read_locks;

    double prob_no_abort_held_read_locks = 1.0;
    double prob_no_abort_held_write_locks = 1.0;

    for (size_t aborter_idx = 0; aborter_idx < kWorkload.kTxnTypes.size(); ++aborter_idx) {
        const auto& aborter_txn = kWorkload.kTxnTypes[aborter_idx];
        const auto& aborter_txn_type = aborter_txn.kTxnType;
        if (aborter_txn_type.kTxnDataAccessPattern->kAccessType == TxnAccessType::RO) {
            continue;
        }

        // blocker is aborted_idx (our txn holding the lock), blocked is j (aborter requesting lock)
        const ConflictProbability& p = blocker_blocked_conflict_matrix[aborted_idx][aborter_idx];
        double p_rw = p.prob_rw;
        double p_wr = p.prob_wr;
        double p_ww = p.prob_ww;

        SpannerGeoKey aborter_key{
            aborter_txn_type.kTxnGeoCategory.kDataReplication,
            aborter_txn_type.kTxnGeoCategory.kDistribution,
            aborter_txn_type.kTxnGeoCategory.kLocality
        };
        auto aborter_it = kSpannerPhaseLatenciesMap.find(aborter_key);
        if (aborter_it == kSpannerPhaseLatenciesMap.end()) {
            throw std::invalid_argument("Unknown transaction category combination");
        }
        double aborter_d_p1 = aborter_it->second.no_locks_phase_1;
        double aborter_d_read = aborter_it->second.only_read_locks;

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

        prob_no_abort_held_read_locks *= std::pow(1.0 - p_rw, count_threatening_our_reads);

        double prob_no_wr = std::pow(1.0 - p_wr, count_threatening_our_writes_wr);
        double prob_no_ww = std::pow(1.0 - p_ww, count_threatening_our_writes_ww);
        prob_no_abort_held_write_locks *= (prob_no_wr * prob_no_ww);
    }

    double prob_survival_overall = prob_no_abort_held_read_locks * prob_no_abort_held_write_locks;
    return 1.0 - prob_survival_overall;
}

std::pair<std::vector<ValueAndProb<double>>, std::vector<ValueAndProb<double>>>
SpannerWithStallTimeLatencyEstimator::CalculateReadAndWriteStallDistributions(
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
        if (txn_B_type.kTxnDataAccessPattern->kAccessType == TxnAccessType::RO) {
            continue;
        }

        // blocker is j, blocked is blocked_idx
        const ConflictProbability& p = blocker_blocked_conflict_matrix[j][blocked_idx];
        double concurrent_read_B = txn_concurrent_counts[j].read_locks_concurrent_txn_count;
        double concurrent_write_B = txn_concurrent_counts[j].read_write_locks_concurrent_txn_count;

        double prob_rw_conflict = 1.0 - std::pow(1.0 - p.prob_rw, concurrent_read_B + concurrent_write_B);
        double prob_wr_conflict = 1.0 - std::pow(1.0 - p.prob_wr, concurrent_write_B);
        double prob_ww_conflict = 1.0 - std::pow(1.0 - p.prob_ww, concurrent_write_B);

        BlockerLatencies bl = GetAdditionalLatencyCausedByBlockerTxn(txn_B_type);

        read_lock_events.emplace_back(bl.additional_latency_by_write_lock, prob_wr_conflict);
        write_lock_events.emplace_back(bl.additional_latency_by_read_lock, prob_rw_conflict);
        write_lock_events.emplace_back(bl.additional_latency_by_write_lock, prob_ww_conflict);
    }

    return {
        CalculateMaxLatencyDistribution(read_lock_events),
        CalculateMaxLatencyDistribution(write_lock_events)
    };
}

DistributionOfLatency SpannerWithStallTimeLatencyEstimator::CalculateSuccessLatencyDistribution(
    size_t blocked_idx,
    double base_success_latency_ms,
    const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
    const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) const {

    auto [dist_read_locks, dist_write_locks] = CalculateReadAndWriteStallDistributions(
        blocked_idx, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    DistributionOfLatency additional_latency_dist = ConvolveLatencyDistributions(dist_read_locks, dist_write_locks);
    return additional_latency_dist.Shift(base_success_latency_ms);
}

}

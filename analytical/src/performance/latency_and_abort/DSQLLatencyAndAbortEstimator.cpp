//
// Created by bori on 6/26/26.
//

#include "DSQLLatencyAndAbortEstimator.h"
#include <stdexcept>
#include <iostream>
#include "../workload/config/TxnDataAccessPattern.h"
#include "../workload/contention/ConflictProbEvaluator.h"
#include "../workload/contention/ConcurrentTransactionCountEstimator.h"
#include <cmath>
#include "latency_utils.h"

namespace performance {

DSQLLatencyAndAbortEstimator::DSQLLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment)
    : CachingCategoricalLatencyAndAbortEstimator<DSQLLatencyCategory>(std::move(db_size), workload, environment) {
    VerifyIfReplicationSupported();

    PopulateCache();
    abort_rates_.reserve(workload.kTxnTypes.size());
    for (size_t i = 0; i < workload.kTxnTypes.size(); ++i) {
        const auto& txn_A_data = workload.kTxnTypes[i];
        const auto& txn_A = txn_A_data.kTxnType;

        DSQLLatencyCategory category_A(txn_A, kEnvironment);
        auto it = categories_cache.find(category_A);
        if (it == categories_cache.end()) {
            throw std::runtime_error("DSQL category not found in cache");
        }
        double commite_time_minus_start_time_ms = it->commite_time_minus_start_time_ms;

        double prob_no_abort_overall = 1.0;

        for (size_t j = 0; j < workload.kTxnTypes.size(); ++j) {
            const auto& txn_B_data = workload.kTxnTypes[j];

            double txn_B_tps = workload.kTxnPerSecond * txn_B_data.kProportion;
            double nr_concurrent_B = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(txn_B_tps, commite_time_minus_start_time_ms);

            ConflictProbability cp = GetConflictProbability(j, i);

            double p_ww_conflict = cp.prob_ww;
            prob_no_abort_overall *= utils::GetNoConflictProbabilityForNTransactions(p_ww_conflict, nr_concurrent_B);
        }

        double abort_rate = 1.0 - prob_no_abort_overall;
        abort_rates_.push_back(std::make_shared<AbortRate>(abort_rate));
    }
}

DSQLLatencyCategory::DSQLLatencyCategory(const TxnType& txn_type, const Environment& env)
    : distribution(txn_type.kTxnGeoCategory.kDistribution),
      locality(txn_type.kTxnGeoCategory.kLocality),
      replication(txn_type.kTxnGeoCategory.kDataReplication),
      access_type(txn_type.GetAccessType()),
      env(env) {
}

double DSQLLatencyCategory::GetCommitTimestampFutureDelta() const {
    assert (replication == TransactionDataReplication::MRR);
    return 1.0 * env.kWRTTMs;
}

DistributionOfLatency DSQLLatencyCategory::GetCommitWaitPenalty(double t_ack_wrtt_count, double t_durable_wrtt_count) const {
    if (access_type == TxnAccessType::RO) {
        return DistributionOfLatency(std::map<double, double>{{0.0, 1.0}});
    }
    std::map<double, double> wait_to_prob;
    for (const auto& clock_uncertainty_and_prob : env.kClockUncertaintyMsEpsilon) {
        double min_wait = 2.0 * clock_uncertainty_and_prob.value + GetCommitTimestampFutureDelta();

        double time_passed = (t_ack_wrtt_count + t_durable_wrtt_count) * env.kWRTTMs;

        wait_to_prob[std::max(min_wait - time_passed, 0.0)] += clock_uncertainty_and_prob.prob;
    }
    return DistributionOfLatency(wait_to_prob);
}

bool DSQLLatencyCategory::Matches(const TxnType& txn_type) const {
    DSQLLatencyCategory temp(txn_type, env);
    return *this == temp;
}

void DSQLLatencyCategory::CalculateLatencies() const {
    double base_read_time_ms = env.kInRegionTxnReadTimeMs;
    double compute_time_ms = env.kComputeTimeMs;
    double base_write_time_ms = env.kInRegionTxnWriteTimeMs;

    double success_latency_ms = 0.0;
    double abort_latency_ms = 0.0;

    if (access_type == TxnAccessType::RO) {
        success_latency_ms = base_read_time_ms + compute_time_ms;
        abort_latency_ms = 0.0;
        commite_time_minus_start_time_ms = 0.0;

        pre_commit_decide_ms_ = base_read_time_ms + compute_time_ms;
        post_commit_ms_ = 0.0;
        post_abort_ms_ = 0.0;

        success_latency_ptr = std::make_shared<ConstantLatency>(success_latency_ms);
    } else {
        double t_adjudicator_decide_wrtt_count = 0.0;
        double t_adjudicator_aggregate_wrtt_count = 0.0;
        double t_durable_wrtt_count = 0.0;
        double t_ack_wrtt_count = 0.0;
        double t_reject_wrtt_count = 0.0;

        if (distribution.write_value == TxnDataDistribution::SR && locality == TransactionLocality(TransactionLocality::Home)) {
            t_adjudicator_decide_wrtt_count = 0.0;
            t_adjudicator_aggregate_wrtt_count = 0.0;
            t_durable_wrtt_count = (replication == TransactionDataReplication::MRR) ? 1.0 : 0.0;
            t_ack_wrtt_count = 0.0;
            t_reject_wrtt_count = 0.0;
        } else if (distribution.write_value == TxnDataDistribution::MR && locality == TransactionLocality(TransactionLocality::Home)) {
            t_adjudicator_decide_wrtt_count = 0.5;
            t_adjudicator_aggregate_wrtt_count = 0.5;
            t_durable_wrtt_count = (replication == TransactionDataReplication::MRR) ? 1.0 : 0.0;
            t_ack_wrtt_count = 0.0;
            t_reject_wrtt_count = 0.0;
        } else if (distribution.write_value == TxnDataDistribution::SR && locality == TransactionLocality(TransactionLocality::Remote)) {
            t_adjudicator_decide_wrtt_count = 0.5;
            t_adjudicator_aggregate_wrtt_count = 0.0;
            t_durable_wrtt_count = (replication == TransactionDataReplication::MRR) ? 1.0 : 0.0;
            t_ack_wrtt_count = 0.5;
            t_reject_wrtt_count = 0.5;
        } else if (distribution.write_value == TxnDataDistribution::MR && locality == TransactionLocality(TransactionLocality::Remote)) {
            t_adjudicator_decide_wrtt_count = 0.5;
            t_adjudicator_aggregate_wrtt_count = 0.5;
            t_durable_wrtt_count = (replication == TransactionDataReplication::MRR) ? 1.0 : 0.0;
            t_ack_wrtt_count = 0.5;
            t_reject_wrtt_count = 0.5;
        } else {
            throw std::invalid_argument("Unknown transaction category combination");
        }

        double read_time_ms = access_type == TxnAccessType::WO ? 0 : base_read_time_ms;

        pre_commit_decide_ms_ = (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count) * env.kWRTTMs + read_time_ms + compute_time_ms;
        post_commit_ms_ = (t_durable_wrtt_count + t_ack_wrtt_count) * env.kWRTTMs + base_write_time_ms;
        post_abort_ms_ = t_reject_wrtt_count * env.kWRTTMs;

        double success_latency_without_commit_wait_penalty_ms = read_time_ms + compute_time_ms + base_write_time_ms +
            (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
             t_durable_wrtt_count + t_ack_wrtt_count) * env.kWRTTMs;
        assert(success_latency_without_commit_wait_penalty_ms == pre_commit_decide_ms_ + post_commit_ms_);
        DistributionOfLatency commit_penalty_dist = GetCommitWaitPenalty(t_ack_wrtt_count, t_durable_wrtt_count);

        abort_latency_ms = read_time_ms + compute_time_ms +
            (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count +
             t_reject_wrtt_count) * env.kWRTTMs;

        commite_time_minus_start_time_ms = read_time_ms + compute_time_ms +
            (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count) * env.kWRTTMs + GetCommitTimestampFutureDelta();

        success_latency_ptr = std::make_shared<DistributionOfLatency>(commit_penalty_dist.Shift(success_latency_without_commit_wait_penalty_ms));
    }

    abort_latency_ptr = std::make_shared<ConstantLatency>(abort_latency_ms);
}

DSQLPhaseLatencies DSQLLatencyAndAbortEstimator::GetPhaseLatencies(const TxnType& txn_type) const {
    DSQLLatencyCategory cat(txn_type, kEnvironment);
    auto it = categories_cache.find(cat);
    if (it != categories_cache.end()) {
        return {
            it->pre_commit_decide_ms_,
            it->post_commit_ms_,
            it->post_abort_ms_
        };
    }
    throw std::invalid_argument("Unknown transaction category combination");
}

std::vector<double> DSQLLatencyAndAbortEstimator::GetPhaseLatenciesForTxn(const TxnType& txn_type) const {
    DSQLPhaseLatencies phases = GetPhaseLatencies(txn_type);
    return {
        phases.pre_commit_decide_ms,
        phases.post_commit_ms,
        phases.post_abort_ms
    };
}

std::vector<std::shared_ptr<AbortRate>> DSQLLatencyAndAbortEstimator::GetAbortRateForTransactionTypes() const {
    return abort_rates_;
}

void DSQLLatencyAndAbortEstimator::VerifyIfReplicationSupported() {
    bool has_srr = false;
    for (const auto& txn_type_data : kWorkload.kTxnTypes) {
        if (txn_type_data.kTxnType.kTxnGeoCategory.kDataReplication == TransactionDataReplication::SRR) {
            has_srr = true;
            break;
        }
    }
    if (has_srr) {
        std::cerr << "Error: DSQL doesn't suport single-region replication for multi-region databases.\n";
        exit(1);
    }
}

}
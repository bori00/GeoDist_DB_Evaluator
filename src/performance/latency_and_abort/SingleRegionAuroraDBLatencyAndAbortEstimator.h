//
// Created by bori on 7/3/26.
//

#pragma once
#include "LatencyAndAbortEstimator.h"

namespace performance {

/**
 * Estimator for a Single-Region Aurora-style DB setup using Serializable Snapshot Isolation (SSI).
 *
 * Latency Modeling:
 * - Success Latency in DB: ReadTime (if reading) + ComputeTime + WriteTime (if writing).
 * - Abort Latency in DB: ReadTime (if reading) + ComputeTime. Writes are omitted since aborted
 *   transactions do not perform/commit writes.
 * - Network Round-Trip time (WRTT): For k regions, we assume a client is co-located with the DB region
 *   with probability 1/k (local txn, no extra network delay), and is in a remote region with probability
 *   (k - 1)/k (incurring 1 WRTT).
 * - Success/Abort Latency Distributions:
 *   - Local transactions: latency_in_DB, with probability 1/k.
 *   - Remote transactions: latency_in_DB + WRTT, with probability (k - 1)/k.
 *
 * Serializable Snapshot Isolation (SSI) Abort Probability Model:
 * - Based on the SSI cycle theorem (Fekete et al.): Any serialization anomaly (cycle in the graph)
 *   involves a dependency chain: T_a --(RW)--> T_b --(RW)--> T_c, where T_c is the first to commit.
 * - We model the probability that transaction T_b aborts as:
 *   P(Abort of T_b) = P(there exists an incoming RW antidependency T_a -> T_b) *
 *                     P(there exists an outgoing RW antidependency T_b -> T_c AND T_c commits before T_b).
 *
 * Mathematical Formulation:
 * 1. Term 1 (P_in): Probability of at least one incoming RW antidependency from any concurrent T_a.
 *    - For a transaction type A, the concurrency window with B is D_a + D_b.
 *    - Expected concurrent transactions of type A is N_A = R_A * (D_a + D_b).
 *    - P_in = 1 - \prod_A (1 - P_RW(A, B))^N_A
 *
 * 2. Term 2 & 3 (P_out_and_commit): Probability that at least one concurrent transaction of type C
 *    exhibits an outgoing RW antidependency T_b -> T_c AND commits before T_b finishes executing.
 *    - For a single transaction of type C, the probability of both conditions holding is:
 *      P_both = P_RW(B, C) * (D_b_pre_commit / (D_b_pre_commit + D_c_pre_commit))
 *      where D_b_pre_commit and D_c_pre_commit are the pre-commit latencies inside the DB (excluding write/commit time).
 *    - The expected concurrent transactions of type C is N_C = R_C * (D_b + D_c).
 *    - P_out_and_commit = 1 - \prod_C (1 - P_both)^N_C
 *
 * 3. WW conflicts (first-committer-wins): T_b also aborts if a conflicting writer commits between T_b's snapshot
 *    and its write, i.e. within D_b_pre_commit.
 *    - P_ww = 1 - \prod_A (1 - P_WW(A, B))^(R_A * D_b_pre_commit)
 *    - P(Abort of T_b) = 1 - (1 - P_in * P_out_and_commit) * (1 - P_ww)
 *
 * Contention Durations (D_a, D_b, D_c):
 * - Durations are represented by the in-DB latencies, as client-to-DB network roundtrip times
 *   occur outside the DB and do not contribute to transaction contention inside the DB storage engine.
 */
class SingleRegionAuroraDBLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    SingleRegionAuroraDBLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;

    std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes() override;

    const std::vector<std::shared_ptr<Latency>>& GetSuccessLatenciesInDB() const;

    const std::vector<double>& GetPreCommitInDBLatenciesMs() const;

    double CalculateAbortProbability(size_t txn_B_idx) const;

private:
    std::vector<std::shared_ptr<Latency>> success_latencies_in_DB_;
    std::vector<std::shared_ptr<Latency>> total_success_latencies_;
    std::vector<std::shared_ptr<Latency>> abort_latencies_;
    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
    std::vector<double> pre_commit_in_DB_latencies_ms_; // = abort_latencies_in_DB_;
};

}

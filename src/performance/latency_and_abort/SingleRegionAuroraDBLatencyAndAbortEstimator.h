//
// Created by bori on 7/3/26.
//

#pragma once
#include "LatencyAndAbortEstimator.h"

namespace performance {

/**
 * We assume a SSI CC algorithm, as in PostgreSQL with some simplifications.
 *
 * Recap of the SSI theorem (Fekete et al.): Every cycle in the serialization history graph contains a sequence of edges
 * T_a -(RW)-> T_b -(RW)-> T_c where each edge is an RW-antidependency. Furthermore, T_c must be the first transaction in
 * the cycle to commit.
 *
 * Specifically, we model P(Abort of T_b) = P(there exists an RW antidependency T_a -> T_b) * P(there exists an RW antidependneyc T_b -> T_c) *
 * * P(T_c committed already, while T_b is still executing).
 *
 * Assuming transaction durations D_a, D_b, D_c, transaction rates R_a, R_b, R_c, and RW conflict probs P_RW(A, B), P_RW(B, C):
 * * The "overlap window" of T_a and T_b, to be concurrent, is D_a + D_b, the number of transactions of type A concurrent with B is
 *      R_A * (D_a + D_b). The prob that there is at least an incoming RW dependency of type A to B is 1 - (1 - P_RW(A, B))^(R_A * (D_a + D_b))
 * * Similarly, the probability of an outgoing RW dependency from B to a transaction of type C is 1 - (1 - P_RW(B, C))^(R_C * (D_b + D_c))
 * * The probability that a given concurrent transaction of type C commits before B can be estimated as D_b / (D_b + D_c). Assuming
 *      k concurrent transaction of type C which are involved in a chain, the probability that at least one of them commits while B is executing is
 *      1 - (D_c / (D_b + D_c))^k
 */
class SingleRegionAuroraDBLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    SingleRegionAuroraDBLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() override;

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() override;

    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() override;

    const std::vector<std::shared_ptr<Latency>>& GetSuccessLatenciesInDB() const;

    double CalculateAbortProbability(size_t txn_B_idx) const;

private:
    std::vector<std::shared_ptr<Latency>> success_latencies_in_DB_;
    std::vector<std::shared_ptr<Latency>> total_success_latencies_;
    std::vector<std::shared_ptr<Latency>> abort_latencies_;
    std::vector<std::shared_ptr<AbortRate>> abort_rates_;
};

}

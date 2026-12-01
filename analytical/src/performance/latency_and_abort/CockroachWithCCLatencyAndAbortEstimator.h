//
// Created by bori on 7/13/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <memory>
#include <vector>
#include "CockroachNetworkingOnlyLatencyAndAbortEstimator.h"

namespace performance {

namespace cockroach_config {
/**
 * This summarizes the distribution of the relative drift between two clocks in the system.
 *
 * Interpretation: if txn A is concurrent with N other transactions, then the "prob" in kHLCRelativeErrorPatterns tells
 * us which percentage of the N other transactions has a relative clock error of "value" compared to A.
 *
 * Note: this corresponds to 2 * epsilon (using the Spanner notations).
 *
 * Note: in the Spanner paper they say the epsilon averages between 1ms and 4ms in production. We set the 2*epsilon such
 * that it averages at 7.5ms. However, we don't have real data about the full distribution for now.
 * TODO(bori00): get real data?
 */
inline const std::vector<ValueAndProb<double>> kHLCRelativeErrorPatterns = {
    {0.0, 0.35},
    {5.0, 0.15},
    {-5.0, 0.15},
    {10.0, 0.15},
    {-10.0, 0.15},
    {50.0, 0.02},
    {-50.0, 0.02},
    {100.0, 0.005},
    {-100.0, 0.005}
};

constexpr double kUncertaintyWindowMs = 500.0;

} // namespace cockroach_config

enum class OperationToExecute {
    READ,
    WRITE
};

class CockroachWithCCLatencyAndAbortEstimatorTestPeer;

class CockroachWithCCLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
    friend class CockroachWithCCLatencyAndAbortEstimatorTestPeer;
public:

    CockroachWithCCLatencyAndAbortEstimator(
        std::shared_ptr<const DBSize> db_size,
        const Workload& workload,
        std::vector<ValueAndProb<double>> hlc_error_patterns = cockroach_config::kHLCRelativeErrorPatterns,
        double uncertainty_window_ms = cockroach_config::kUncertaintyWindowMs,
        const Environment& environment = kDefaultEnvironment);

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override;
    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override;
    std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const override;
    std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes() override;

    /**
     * Computes how much additional latency each txn type incurs, beyond the networking only base latencies, due to read
     * refreshes and
     */
    void ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    /**
     * @brief Computes deadlock abort rates for each transaction type in the workload.
     */
    void ComputeDeadlockAbortRates();

    const std::vector<std::shared_ptr<DistributionOfLatency>>& GetAdditionalSuccessLatencies() const {
        return additional_success_latencies;
    }

    const std::vector<std::shared_ptr<DistributionOfLatency>>& GetDeadlockAbortLatencies() const {
        return deadlock_abort_latencies;
    }

    CockroachPhaseLatencies GetPhaseLatencies(const TxnType& txn_type) const {
        return networking_estimator.GetPhaseLatencies(txn_type);
    }

    /**
     * Estimates the probability and duration distribution of stalls experienced by a transaction
     * trying to acquire read or write locks at a given point in time (since_txn_start_ms) after its start.
     *
     * Stalls occur in CockroachDB when a transaction encounters an existing, uncommitted write intent
     * (blocker transaction) that has a logically lower timestamp (HLC clock value) than the stalled transaction.
     *
     * @param since_txn_start_ms Physical time elapsed since the timestamp of the stalled transaction (in milliseconds).
     * @param lock_to_acquire The type of lock being requested (READ or WRITE).
     * @param stalled_txn_type The type and access pattern of the stalled transaction.
     * @return DistributionOfLatency containing the probabilities of various stall durations, including 0.0 ms if no stall occurs.
     */
    DistributionOfLatency GetStallTimeDistributionForWaitingForWriteIntent(double since_txn_start_ms, OperationToExecute lock_to_acquire, const TxnType& stalled_txn_type) const;

    /**
     * @brief Computes the probability distribution of the amount by which a transaction's
     *        timestamp is pushed ahead due to a read refresh.
     *
     * @param since_txn_start_ms Physical time elapsed since the timestamp of the stalled transaction (in milliseconds).
     * @param uncertainty_window_length_ms The uncertainty window length relative to the current transaction timestamp.
     * @param lock_to_acquire The type of lock being requested (READ or WRITE).
     * @param txn_type The type and access pattern of the transaction.
     * @return std::vector<ValueAndProb<double>>  containing the probabilities of various push-ahead amounts, including 0.0 ms if no refresh occurs.
     */
    std::vector<ValueAndProb<double>>  GetProbOfReadRefreshTrigger(double since_txn_start_ms, double uncertainty_window_length_ms, OperationToExecute lock_to_acquire, const TxnType& txn_type) const;

    /**
     * @brief Computes the overall probability that a read refresh fails because a concurrent
     *        transaction has committed with a transaction timestamp in the range (0, new_timestamp_ms)
     *        up until real time since_start_time_ms.
     *
     * @param since_start_time_ms Physical time elapsed since the timestamp of the stalled transaction (in milliseconds).
     * @param new_timestamp_ms The new timestamp to check up to (in milliseconds).
     * @param txn_type The type and access pattern of the transaction.
     * @return The probability that the read refresh fails (a value between 0.0 and 1.0).
     */
    double GetProbOfReadRefreshFailing(double since_start_time_ms, double new_timestamp_ms, const TxnType& txn_type) const;

    /**
     * @brief Determines whether a transaction type is local.
     *        A transaction is considered local if its write distribution is SR (Single Region)
     *        and its locality is Home.
     *
     * @param txn_type The transaction type.
     * @return True if the transaction is local, false otherwise.
     */
    bool IsLocal(const TxnType& txn_type) const;

    /**
     * @brief Determines whether a transaction type is local for reads.
     */
    bool IsReadLocal(const TxnType& txn_type) const;

    /**
     * @brief Determines whether a transaction type is local for writes.
     */
    bool IsWriteLocal(const TxnType& txn_type) const;

    /**
     * @brief Calculates the time (in milliseconds) a read refresh takes for a transaction.
     *        It takes environment::kWRTTMs for not-local transactions and
     *        environment::kInRegionTxnReadTimeMs for local ones.
     *
     * @param txn_type The transaction type.
     * @return The duration of a read refresh in milliseconds.
     */
    double GetReadRefreshTime(const TxnType& txn_type) const;

    /**
     * @brief Computes the overall probability that a read refresh is triggered and pushes the
     *        transaction timestamp beyond a given threshold.
     *
     * @param since_txn_start_ms Physical time elapsed since the timestamp of the stalled transaction (in milliseconds).
     * @param uncertainty_window_length_ms The uncertainty window length relative to the current transaction timestamp.
     * @param lock_to_acquire The type of lock being requested (READ or WRITE).
     * @param txn_type The type and access pattern of the transaction.
     * @param given_timestamp The threshold timestamp (in milliseconds).
     * @return The sum of probabilities for timestamp pushes greater than given_timestamp.
     */
    double GetProbOfReadRefreshTriggerBeyondGivenTimestamp(
        double since_txn_start_ms,
        double uncertainty_window_length_ms,
        OperationToExecute lock_to_acquire,
        const TxnType& txn_type,
        double given_timestamp) const;

    /**
     * @brief Estimates the expected number of WW conflict cycles of length 2 that each 
     *        transaction of type A would get into.
     */
    double GetExpectedWWConflictCyclesOfLengthTwo(size_t txn_type_idx) const;

    /**
     * @brief Calculates the probability that a transaction of type A gets aborted because of getting into a deadlock.
     *
     * For now, we only consider deadlocks of 2 txns - cycles of length 2. We consider that for every cycle that a txn
     * can get into, it gets aborted with probability 0.5.
     */
    double GetProbOfAbortDueToDeadlock(size_t txn_type_idx) const;

private:
    CockroachNetworkingOnlyLatencyAndAbortEstimator networking_estimator;
    std::vector<ValueAndProb<double>> hlc_error_patterns;
    double uncertainty_window_ms;

    std::vector<std::shared_ptr<DistributionOfLatency>> additional_success_latencies;
    std::vector<std::shared_ptr<DistributionOfLatency>> read_refresh_abort_latencies;
    std::vector<std::shared_ptr<AbortRate>> read_refresh_abort_rates;
    std::vector<std::shared_ptr<AbortRate>> deadlock_abort_rates;
    std::vector<std::shared_ptr<DistributionOfLatency>> deadlock_abort_latencies;

    std::vector<std::shared_ptr<Latency>> success_latencies;
    std::vector<std::shared_ptr<Latency>> abort_latencies;
    std::vector<std::shared_ptr<AbortRate>> abort_rates;

    void ComputeFinalLatenciesAndAbortRates();
};

} // namespace performance

#pragma once

#include <memory>
#include "LatencyAndAbortEstimator.h"
#include "AbortRate.h"

namespace performance::utils {

static constexpr double kMinProbabilityThreshold = 0.001;

/**
 * @brief Calculates the expected total transaction runtime distribution considering aborts and retries.
 *        It computes the convolved failure latencies and success latency for each attempt number n,
 *        combining them into a mixture distribution weighted by the probability of succeeding on the nth attempt.
 *        The summation terminates once the probability of reaching the nth attempt drops below 0.1%.
 * @param success_latency The success latency distribution or constant latency.
 * @param abort_latency The abort/failure latency distribution or constant latency.
 * @param abort_rate The attempt-specific or constant abort rates.
 */
DistributionOfLatency CalculateExpectedTotalRuntimeWithRetries(
    const std::shared_ptr<Latency>& success_latency,
    const std::shared_ptr<Latency>& abort_latency,
    const std::shared_ptr<AbortRate>& abort_rate,
    double bin_size_ms = 0.0);

/**
 * @brief Calculates the overall distribution of the maximum latency when multiple independent events
 *        can occur, assuming each event has a latency and a probability. Since the events can happen
 *        simultaneously, the overall latency is the "dominant one" out of all events that occurred, i.e. maximum latency of all occurred events.
 *        If no event occurs, the latency is 0.0.
 * @param events A vector of latency and probability pairs.
 * @return A vector of ValueAndProb<double> representing the maximum latency distribution.
 */
std::vector<ValueAndProb<double>> CalculateLatencyDistributionFromSetOfExclusiveEvents(
    const std::vector<ValueAndProb<double>>& events);

/**
 * @brief Convolves two discrete probability distributions of latencies.
 * @param dist_A First distribution as a vector of latency and probability pairs.
 * @param dist_B Second distribution as a vector of latency and probability pairs.
 * @return The convolved DistributionOfLatency.
 */
DistributionOfLatency ConvolveLatencyDistributions(
    const std::vector<ValueAndProb<double>>& dist_A,
    const std::vector<ValueAndProb<double>>& dist_B);

/**
 * @brief Unifies a set of latency distributions, each associated with the probability of it being effective.
 *        Since the probabilities might not sum to 1.0, they are first normalized.
 * @param distributions A vector of DistributionOfLatency and double probability pairs.
 * @return The unified overall DistributionOfLatency.
 */
DistributionOfLatency UnifyLatencyDistributions(
    const std::vector<ValueAndProb<DistributionOfLatency>>& distributions);

/**
 * @brief Calculates the probability that at least one conflict occurs among txn_count concurrent transactions,
 *        given an individual conflict probability p_individual_conflict.
 *        Formula: 1 - (1 - p_individual_conflict)^txn_count
 */
double GetConflictProbabilityForNTransactions(double p_individual_conflict, double txn_count);

/**
 * @brief Calculates the probability that no conflict occurs among txn_count concurrent transactions,
 *        given an individual conflict probability p_individual_conflict.
 *        Formula: (1 - p_individual_conflict)^txn_count
 */
double GetNoConflictProbabilityForNTransactions(double p_individual_conflict, double txn_count);

} // namespace performance::utils

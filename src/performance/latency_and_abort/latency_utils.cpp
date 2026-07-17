#include "latency_utils.h"
#include "math_utils.h"
#include <map>
#include <vector>
#include <stdexcept>
#include <cmath>
#include <limits>

namespace performance::utils {

namespace {

// Helper to convolve two discrete probability distributions
std::vector<ValueAndProb<double>> Convolve(
    const std::vector<ValueAndProb<double>>& dist_A,
    const std::vector<ValueAndProb<double>>& dist_B) {
    std::map<double, double> convolved;
    for (const auto& a : dist_A) {
        for (const auto& b : dist_B) {
            convolved[a.value + b.value] += a.prob * b.prob;
        }
    }
    std::vector<ValueAndProb<double>> result;
    result.reserve(convolved.size());
    for (const auto& pair : convolved) {
        result.emplace_back(pair.first, pair.second);
    }
    return result;
}

} // namespace

DistributionOfLatency CalculateExpectedTotalRuntimeWithRetries(
    const std::shared_ptr<Latency>& success_latency,
    const std::shared_ptr<Latency>& abort_latency,
    const std::shared_ptr<AbortRate>& abort_rate,
    double bin_size_ms) {

    if (!success_latency) {
        throw std::invalid_argument("success_latency pointer cannot be null");
    }
    if (!abort_latency) {
        throw std::invalid_argument("abort_latency pointer cannot be null");
    }
    if (!abort_rate) {
        throw std::invalid_argument("abort_rate pointer cannot be null");
    }

    std::vector<ValueAndProb<double>> success_dist = math::Quantize(success_latency->GetDistribution(), bin_size_ms);
    std::vector<ValueAndProb<double>> abort_dist = math::Quantize(abort_latency->GetDistribution(), bin_size_ms);

    // Track the distribution of failing the first n-1 attempts
    // For n=1, we have convolved 0 failures, which has latency 0.0 with probability 1.0
    std::vector<ValueAndProb<double>> current_failures_dist = { {0.0, 1.0} };

    // Mixture distribution map: value -> prob
    std::map<double, double> mixture_map;
    double total_prob_collected = 0.0;

    double prob_reach_n = 1.0;
    size_t n = 1;

    while (prob_reach_n >= kMinProbabilityThreshold) {
        double current_abort_rate = abort_rate->GetRate(n - 1);
        double prob_success_on_n = prob_reach_n * (1.0 - current_abort_rate);

        if (prob_success_on_n > 0.0) {
            // Convolve current failures latency and 1 success latency
            std::vector<ValueAndProb<double>> convolved_n = Convolve(current_failures_dist, success_dist);

            // Add the probability-weighted convolved distribution to the mixture
            for (const auto& vp : convolved_n) {
                mixture_map[vp.value] += vp.prob * prob_success_on_n;
            }
            total_prob_collected += prob_success_on_n;
        }

        // Prepare failures distribution for next attempt (n+1)
        // Only convolve if the probability of reaching attempt n+1 is above the threshold
        if (prob_reach_n * current_abort_rate >= kMinProbabilityThreshold) {
            current_failures_dist = Convolve(current_failures_dist, abort_dist);
        }

        prob_reach_n *= current_abort_rate;
        n++;

        // Safety limit to prevent infinite loops if abort rate is always 1.0
        if (n > 100) {
            break;
        }
    }

    // If the loop terminated because of the safety limit, the remaining probability (prob_reach_n) is non-negligible.
    // We attribute this remaining probability to infinity.
    if (prob_reach_n >= kMinProbabilityThreshold) {
        mixture_map[std::numeric_limits<double>::infinity()] = prob_reach_n;
    }

    return DistributionOfLatency(mixture_map).Normalize();
}

std::vector<ValueAndProb<double>> CalculateLatencyDistributionFromSetOfExclusiveEvents(
    const std::vector<ValueAndProb<double>>& events) {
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

DistributionOfLatency ConvolveLatencyDistributions(
    const std::vector<ValueAndProb<double>>& dist_A,
    const std::vector<ValueAndProb<double>>& dist_B) {
    return DistributionOfLatency(Convolve(dist_A, dist_B));
}

DistributionOfLatency UnifyLatencyDistributions(
    const std::vector<ValueAndProb<DistributionOfLatency>>& distributions) {
    if (distributions.empty()) {
        throw std::invalid_argument("Input vector of distributions cannot be empty");
    }

    double total_weight = 0.0;
    for (const auto& entry : distributions) {
        total_weight += entry.prob;
    }

    if (total_weight < 1e-9) {
        throw std::runtime_error("Cannot unify distributions with total probability close to 0");
    }

    std::map<double, double> combined_map;
    for (const auto& entry : distributions) {
        double weight = entry.prob / total_weight;
        const DistributionOfLatency& dist = entry.value;
        for (const auto& vp : dist.GetDistribution()) {
            combined_map[vp.value] += vp.prob * weight;
        }
    }

    return DistributionOfLatency(combined_map);
}

double GetConflictProbabilityForNTransactions(double p_individual_conflict, double txn_count) {
    return 1.0 - GetNoConflictProbabilityForNTransactions(p_individual_conflict, txn_count);
}

double GetNoConflictProbabilityForNTransactions(double p_individual_conflict, double txn_count) {
    assert(txn_count >= 0);
    if (txn_count >= 1.0) {
        return std::pow(1.0 - p_individual_conflict, txn_count);
    } else {
        // With prob 1-txn_count, there are no transactions at all.
        // With prob txn_count there is one transaction, which
        // Formula: (1 - txn_count) + txn_count * (1 - p_individual_conflict)
        // Simplified formula: 1 - txn_count * p_individual_conflict
        // Note: if we assumed that txns are arriving according to a Poisson distribution
        // with rate N=txn_count, we'd get the formula e^(-N*p). Our formula is a first order approximation of this one.
        return (1 - txn_count) + txn_count * (1 - p_individual_conflict);
    }
}

} // namespace performance::utils

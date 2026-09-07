#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/TrendAnalysis.h"

// Stopping-criteria engine for the transaction-list simulators (2PL, Cockroach).
//
// Both derive convergence from the same six routines over their live transaction
// list. They differ only in three accessors -- the clock member, which timestamp
// latency is measured from, and how "aborted" is spelled -- and in the constants
// below, which are supplied as a preset rather than hardcoded.
//
// CRTP so the accessors inline; the derived class provides ConvCurrentTime(),
// ConvTransactions(), ConvRefStart(txn), ConvIsAborted(txn), ConvNumCategories(),
// ConvCategoryWeight(i) and ConvTargetTxnPerSecond().

namespace sim_core {

/// Stopping-criteria constants.
///
/// 2PL and Cockroach used to differ here -- 0.99 vs 0.975, `>` vs `>=`, and a
/// minimum of 5 vs 20 stability-window transactions. Those divergences were
/// unintentional; both now use `rate >= 0.99` over at least 20 stability-window
/// transactions, so their convergence decisions are directly comparable.
struct ConvergenceConfig {
    double saturation_abort_rate_threshold{0.99};
    size_t min_txns_stability{20};
    size_t min_txns_saturation{25};
    /// Fraction of the requested transactions that must have committed over the
    /// throughput window for the run to count as keeping up.
    double min_throughput_ratio{0.99};
    /// Requested transactions the throughput window must span, widening it if the
    /// caller's is shorter. At 100 a one- or two-transaction edge effect stays
    /// inside the 1% tolerance; at 5 it would not.
    size_t min_txns_throughput{100};
};

namespace convergence_presets {

/// Shared by every transaction-list simulator.
inline ConvergenceConfig FamilyA() { return ConvergenceConfig{}; }

}  // namespace convergence_presets

template <typename Derived>
class ConvergenceDriver {
public:
    explicit ConvergenceDriver(const ConvergenceConfig& cfg) : cfg_(cfg) {}

    const ConvergenceConfig& convergence_config() const { return cfg_; }

    /**
     * @brief Computes T_completed_up_to: simulation timestamp up to which all dispatched transactions have completed.
     */
    double GetTCompletedUpTo() const {
        bool found = false;
        double earliest_in_flight = d().ConvCurrentTime();
        for (const auto& txn : d().ConvTransactions()) {
            if (!txn->end_timestamp.has_value()) {
                if (!found || d().ConvRefStart(txn) < earliest_in_flight) {
                    earliest_in_flight = d().ConvRefStart(txn);
                    found = true;
                }
            }
        }
        // Bound excludes the first violator: everything strictly before it
        // satisfies the property, so report one unit earlier.
        return found ? earliest_in_flight - 1.0 : earliest_in_flight;
    }

    /**
     * @brief Computes T_resolved_up_to: simulation timestamp up to which all transactions have completed OR their 1st attempt has aborted.
     */
    double GetTResolvedUpTo() const {
        bool found = false;
        double earliest_unresolved = d().ConvCurrentTime();
        for (const auto& txn : d().ConvTransactions()) {
            if (txn->attempt_count == 1 && !d().ConvIsAborted(txn) && !txn->end_timestamp.has_value()) {
                if (!found || d().ConvRefStart(txn) < earliest_unresolved) {
                    earliest_unresolved = d().ConvRefStart(txn);
                    found = true;
                }
            }
        }
        // Bound excludes the first violator; see GetTCompletedUpTo.
        return found ? earliest_unresolved - 1.0 : earliest_unresolved;
    }

    /**
     * @brief Checks if 1st-attempt abort rate exceeds 0.99 for any category over at least cfg_.min_txns_saturation transactions ending at window_end.
     */
    bool CheckAbortRateSaturation(double default_window_start, double window_end) const {
        size_t num_cats = d().ConvNumCategories();
        if (num_cats == 0) return false;

        for (size_t c = 0; c < num_cats; ++c) {
            std::vector<double> all_cat_attempt1_starts;
            std::vector<bool> all_cat_attempt1_aborted;

            for (const auto& txn : d().ConvTransactions()) {
                if (txn->category_index == c && d().ConvRefStart(txn) <= window_end) {
                    all_cat_attempt1_starts.push_back(d().ConvRefStart(txn));
                    all_cat_attempt1_aborted.push_back(d().ConvIsAborted(txn) || txn->attempt_count > 1);
                }
            }

            // Never declare saturation if there are not at least 25 transactions total for this category
            if (all_cat_attempt1_starts.size() < cfg_.min_txns_saturation) {
                continue;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (double ts : all_cat_attempt1_starts) {
                if (ts >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < cfg_.min_txns_saturation) {
                size_t target_idx = all_cat_attempt1_starts.size() - cfg_.min_txns_saturation;
                cat_window_start = all_cat_attempt1_starts[target_idx];
            }

            uint64_t total = 0;
            uint64_t aborted = 0;
            for (size_t i = 0; i < all_cat_attempt1_starts.size(); ++i) {
                if (all_cat_attempt1_starts[i] >= cat_window_start) {
                    total++;
                    if (all_cat_attempt1_aborted[i]) {
                        aborted++;
                    }
                }
            }

            if (total >= cfg_.min_txns_saturation) {
                double rate = static_cast<double>(aborted) / static_cast<double>(total);
                if (rate >= cfg_.saturation_abort_rate_threshold) {
                    return true;
                }
            }
        }
        return false;
    }

    /**
     * @brief Checks whether the committed throughput over the window ending at the current time
     *        reaches the requested rate.
     *
     * Counts commits by end_timestamp rather than arrivals by start_timestamp. Arrivals are an
     * open loop -- the next one is scheduled unconditionally -- so a start-indexed count over any
     * interval is the requested rate by construction and can never fail. Commits can.
     *
     * Anchored at the current time, not at t_completed: the abort and stability checks both end at
     * t_completed, which by definition is drained, so neither can see a backlog building up after
     * it. A system falling behind commits fewer than it was asked for, whatever the drained past
     * looks like.
     *
     * Only commits count. A transaction that aborted for good was not delivered, so a no-retry run
     * whose abort rate exceeds 1 - min_throughput_ratio cannot satisfy this and will run to the
     * cutoff -- which is the intended reading of "the database cannot fulfil the requested rate".
     *
     * @param window_ms Preferred window length, widened if it would span fewer than
     *        cfg_.min_txns_throughput requested transactions.
     */
    bool CheckThroughputMet(double window_ms) const {
        double tps = d().ConvTargetTxnPerSecond();
        if (tps <= 0.0) return true;

        double window = std::max(window_ms, (static_cast<double>(cfg_.min_txns_throughput) / tps) * 1000.0);
        double now = d().ConvCurrentTime();
        double window_start = now - window;
        // Less history than the window: nothing to conclude yet, so do not conclude success.
        if (window_start < 0.0) return false;

        size_t committed = 0;
        for (const auto& txn : d().ConvTransactions()) {
            if (d().ConvIsAborted(txn) || !txn->end_timestamp.has_value()) continue;
            double end = txn->end_timestamp.value();
            if (end >= window_start && end <= now) {
                committed++;
            }
        }

        double expected = tps * window / 1000.0;
        return static_cast<double>(committed) >= cfg_.min_throughput_ratio * expected;
    }

    /**
     * @brief Checks if any transaction category shows a significantly increasing trend in latency or abort rate over window [window_start, window_end].
     */
    bool CheckStabilityTrends(double window_start, double window_end) const {
        size_t num_cats = d().ConvNumCategories();
        if (num_cats == 0) return false;

        std::vector<std::vector<DataPoint>> cat_latencies(num_cats);
        std::vector<std::vector<DataPoint>> cat_aborts(num_cats);

        for (const auto& txn : d().ConvTransactions()) {
            if (d().ConvRefStart(txn) >= window_start && d().ConvRefStart(txn) <= window_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    if (!d().ConvIsAborted(txn) && txn->end_timestamp.has_value()) {
                        double lat = txn->end_timestamp.value() - d().ConvRefStart(txn);
                        cat_latencies[c].push_back(DataPoint{d().ConvRefStart(txn), lat});
                        cat_aborts[c].push_back(DataPoint{d().ConvRefStart(txn), txn->attempt_count > 1 ? 1.0 : 0.0});
                    } else if (txn->is_aborted) {
                        cat_aborts[c].push_back(DataPoint{d().ConvRefStart(txn), 1.0});
                    }
                }
            }
        }

        for (size_t c = 0; c < num_cats; ++c) {
            auto bucketed_lat = aggregate_into_time_buckets(cat_latencies[c], 100.0);
            if (is_significantly_increasing_time_aware(bucketed_lat)) {
                return true;
            }
            auto bucketed_ab = aggregate_into_time_buckets(cat_aborts[c], 100.0);
            if (is_significantly_increasing_time_aware(bucketed_ab)) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Returns t_start adjusted to an earlier timestamp if the window [t_start, t_end] contains fewer
     *        than cfg_.min_txns_stability transactions for any category.
     */
    double GetAdjustedTStartForMinTxnCount(double t_start, double t_end) const {
        size_t num_cats = d().ConvNumCategories();
        if (num_cats == 0) return t_start;

        std::vector<size_t> cat_window_counts(num_cats, 0);
        for (const auto& txn : d().ConvTransactions()) {
            if (d().ConvRefStart(txn) >= t_start && d().ConvRefStart(txn) <= t_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_window_counts[c]++;
                }
            }
        }

        bool all_sufficient = true;
        for (size_t c = 0; c < num_cats; ++c) {
            if (cat_window_counts[c] < cfg_.min_txns_stability) {
                all_sufficient = false;
                break;
            }
        }

        // Fast path: if all categories already have enough transactions in [t_start, t_end], return immediately
        if (all_sufficient) {
            return t_start;
        }

        // Slow path: collect start timestamps up to t_end only when adjustment is needed
        std::vector<std::vector<double>> cat_txn_starts(num_cats);
        for (const auto& txn : d().ConvTransactions()) {
            if (d().ConvRefStart(txn) <= t_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_txn_starts[c].push_back(d().ConvRefStart(txn));
                }
            }
        }

        double new_t_start = t_start;

        for (size_t c = 0; c < num_cats; ++c) {
            if (cat_window_counts[c] >= cfg_.min_txns_stability) continue;

            auto& starts = cat_txn_starts[c];
            if (starts.empty()) continue;
            std::sort(starts.begin(), starts.end());

            if (starts.size() >= cfg_.min_txns_stability) {
                double req_start = starts[starts.size() - cfg_.min_txns_stability];
                if (req_start < new_t_start) {
                    new_t_start = req_start;
                }
            } else {
                double req_start = starts.front();
                if (req_start < new_t_start) {
                    new_t_start = req_start;
                }
            }
        }

        return std::max(0.0, new_t_start);
    }

    /**
     * @brief Checks if every category with non-zero weight has at least min_count transactions in [window_start, window_end].
     */
    bool HasEnoughTxnsPerCategory(double window_start, double window_end, size_t min_count) const {
        size_t num_cats = d().ConvNumCategories();
        if (num_cats == 0) return true;

        std::vector<size_t> cat_counts(num_cats, 0);
        for (const auto& txn : d().ConvTransactions()) {
            if (d().ConvRefStart(txn) >= window_start && d().ConvRefStart(txn) <= window_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_counts[c]++;
                }
            }
        }

        for (size_t c = 0; c < num_cats; ++c) {
            if (d().ConvCategoryWeight(c) > 0.0 && cat_counts[c] < min_count) {
                return false;
            }
        }
        return true;
    }

protected:
    const Derived& d() const { return *static_cast<const Derived*>(this); }

    ConvergenceConfig cfg_;
};

}  // namespace sim_core

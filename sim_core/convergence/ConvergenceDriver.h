#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

#include "sim_core/utils/DataPoint.h"
#include "sim_core/utils/TrendAnalysis.h"

// Stopping-criteria engine for the transaction-list simulators (2PL, Cockroach).
//
// Both derive convergence from the same six routines over their live transaction
// list. They differ only in three accessors -- the clock member, which timestamp
// latency is measured from, and how "aborted" is spelled -- and in the constants
// below, which are supplied as a preset rather than hardcoded.
//
// CRTP so the accessors inline; the derived class provides ConvCurrentTime(),
// ConvTransactions(), ConvRefStart(txn), ConvIsAborted(txn), ConvNumCategories()
// and ConvCategoryWeight(i).

namespace sim_core {

/// Stopping-criteria constants. These genuinely differ between the two
/// simulators today; the presets below preserve each one's current values so
/// extracting this engine changes no results. Harmonizing them is a separate,
/// deliberate decision requiring a full re-run.
struct ConvergenceConfig {
    double saturation_abort_rate_threshold{0.99};
    /// 2PL tests `rate > threshold`; Cockroach tests `rate >= threshold`.
    bool saturation_threshold_inclusive{false};
    size_t min_txns_stability{5};
    size_t min_txns_saturation{25};
};

namespace convergence_presets {

inline ConvergenceConfig TwoPL() {
    ConvergenceConfig c;
    c.saturation_abort_rate_threshold = 0.99;
    c.saturation_threshold_inclusive = false;
    c.min_txns_stability = 5;
    c.min_txns_saturation = 25;
    return c;
}

inline ConvergenceConfig Cockroach() {
    ConvergenceConfig c;
    // TODO(bori00): set back to 0.99 and run for longer.
    c.saturation_abort_rate_threshold = 0.975;
    c.saturation_threshold_inclusive = true;
    c.min_txns_stability = 20;
    c.min_txns_saturation = 25;
    return c;
}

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
        double earliest_in_flight = d().ConvCurrentTime();
        for (const auto& txn : d().ConvTransactions()) {
            if (!txn->end_timestamp.has_value()) {
                if (d().ConvRefStart(txn) < earliest_in_flight) {
                    earliest_in_flight = d().ConvRefStart(txn);
                }
            }
        }
        return earliest_in_flight;
    }

    /**
     * @brief Computes T_resolved_up_to: simulation timestamp up to which all transactions have completed OR their 1st attempt has aborted.
     */
    double GetTResolvedUpTo() const {
        double earliest_unresolved = d().ConvCurrentTime();
        for (const auto& txn : d().ConvTransactions()) {
            if (txn->attempt_count == 1 && !d().ConvIsAborted(txn) && !txn->end_timestamp.has_value()) {
                if (d().ConvRefStart(txn) < earliest_unresolved) {
                    earliest_unresolved = d().ConvRefStart(txn);
                }
            }
        }
        return earliest_unresolved;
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
                const bool saturated = cfg_.saturation_threshold_inclusive
                                          ? (rate >= cfg_.saturation_abort_rate_threshold)
                                          : (rate > cfg_.saturation_abort_rate_threshold);
                if (saturated) {
                    return true;
                }
            }
        }
        return false;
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

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <queue>
#include <vector>
#include "LockingSystem.h"
#include "SimulationResult.h"
#include "Transaction.h"
#include "Workload.h"

/**
 * @brief Discrete simulation event types representing transaction phase transitions.
 */
enum class EventType {
    TxnArrival,
    NoLocksPhase1Done,
    ReadPhaseDone,
    WritePhaseDone
};

/**
 * @brief Event structure stored in the simulation priority queue.
 */
/**
 * @brief Event structure stored in the simulation priority queue.
 */
struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

/**
 * @brief Comparator for Event min-heap priority queue (earliest timestamp first).
 */
struct EventPriorityCompare {
    bool operator()(const Event& a, const Event& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

/// Maximum simulation wall-clock time limit (in ms) before forcing an early exit (1000s).
constexpr double kMaxSimulationTimeCutoffMs = 1000000.0;

/// Minimum number of transactions per category required in the stability window.
constexpr size_t kMinTxnsPerCategoryInStabilityWindow = 5;

/// Minimum number of transactions per category required for abort rate saturation.
constexpr size_t kMinTxnsPerCategoryInSaturationWindow = 25;

/**
 * @brief Discrete Event Simulator for Two-Phase Locking (2PL) concurrency control.
 *
 * Simulates transaction arrivals, locking request phases, lock contention, aborts/retries,
 * and computes overall performance, latency distributions, and stability metrics.
 */
class Simulator {
public:
    const Workload& workload;
    LockingSystem locking_system;

    double stability_interval_ms{5000.0};
    double check_interim_time_ms{1000.0};
    double check_abort_rate_saturation_ms{1000.0};
    double max_simulation_time_cutoff_ms{kMaxSimulationTimeCutoffMs};

    Simulator(const Workload& wl)
        : workload(wl), locking_system(wl.db) {
        if (workload.kTxnPerSecond > 0.0) {
            stability_interval_ms = std::max((100.0 / workload.kTxnPerSecond) * 1000.0, 5000.0);
        }
        check_interim_time_ms = stability_interval_ms / 5.0;
        check_abort_rate_saturation_ms = stability_interval_ms / 5.0;

        double min_weight = 1.0;
        for (const auto& cat_pair : workload.categories) {
            if (cat_pair.second > 0.0 && cat_pair.second < min_weight) {
                min_weight = cat_pair.second;
            }
        }
        if (workload.kTxnPerSecond > 0.0 && min_weight > 0.0) {
            double req_cutoff = (kMinTxnsPerCategoryInStabilityWindow * 3.0) / (min_weight * workload.kTxnPerSecond) * 1000.0;
            max_simulation_time_cutoff_ms = std::max(kMaxSimulationTimeCutoffMs, req_cutoff);
        }
    }

    double GetCurrentTime() const { return current_time_; }

    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const { return transactions_; }

    /**
     * @brief Computes T_completed_up_to: simulation timestamp up to which all dispatched transactions have completed.
     */
    double GetTCompletedUpTo() const {
        double earliest_in_flight = current_time_;
        for (const auto& txn : transactions_) {
            if (!txn->end_timestamp.has_value()) {
                if (txn->start_timestamp < earliest_in_flight) {
                    earliest_in_flight = txn->start_timestamp;
                }
            }
        }
        return earliest_in_flight;
    }

    /**
     * @brief Computes T_resolved_up_to: simulation timestamp up to which all transactions have completed OR their 1st attempt has aborted.
     */
    double GetTResolvedUpTo() const {
        double earliest_unresolved = current_time_;
        for (const auto& txn : transactions_) {
            if (txn->attempt_count == 1 && !txn->is_aborted && !txn->end_timestamp.has_value()) {
                if (txn->start_timestamp < earliest_unresolved) {
                    earliest_unresolved = txn->start_timestamp;
                }
            }
        }
        return earliest_unresolved;
    }

    /**
     * @brief Checks if 1st-attempt abort rate exceeds 0.99 for any category over at least kMinTxnsPerCategoryInSaturationWindow transactions ending at window_end.
     */
    bool CheckAbortRateSaturation(double default_window_start, double window_end) const {
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return false;

        for (size_t c = 0; c < num_cats; ++c) {
            std::vector<double> all_cat_attempt1_starts;
            std::vector<bool> all_cat_attempt1_aborted;

            for (const auto& txn : transactions_) {
                if (txn->category_index == c && txn->start_timestamp <= window_end) {
                    all_cat_attempt1_starts.push_back(txn->start_timestamp);
                    all_cat_attempt1_aborted.push_back(txn->is_aborted || txn->attempt_count > 1);
                }
            }

            // Never declare saturation if there are not at least 25 transactions total for this category
            if (all_cat_attempt1_starts.size() < kMinTxnsPerCategoryInSaturationWindow) {
                continue;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (double ts : all_cat_attempt1_starts) {
                if (ts >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < kMinTxnsPerCategoryInSaturationWindow) {
                size_t target_idx = all_cat_attempt1_starts.size() - kMinTxnsPerCategoryInSaturationWindow;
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

            if (total >= kMinTxnsPerCategoryInSaturationWindow) {
                double rate = static_cast<double>(aborted) / static_cast<double>(total);
                if (rate > 0.99) {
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
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return false;

        std::vector<std::vector<DataPoint>> cat_latencies(num_cats);
        std::vector<std::vector<DataPoint>> cat_aborts(num_cats);

        for (const auto& txn : transactions_) {
            if (txn->start_timestamp >= window_start && txn->start_timestamp <= window_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    if (!txn->is_aborted && txn->end_timestamp.has_value()) {
                        double lat = txn->end_timestamp.value() - txn->start_timestamp;
                        cat_latencies[c].push_back(DataPoint{txn->start_timestamp, lat});
                        cat_aborts[c].push_back(DataPoint{txn->start_timestamp, txn->attempt_count > 1 ? 1.0 : 0.0});
                    } else if (txn->is_aborted) {
                        cat_aborts[c].push_back(DataPoint{txn->start_timestamp, 1.0});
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
     *        than kMinTxnsPerCategoryInStabilityWindow transactions for any category.
     */
    double GetAdjustedTStartForMinTxnCount(double t_start, double t_end) const {
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return t_start;

        std::vector<size_t> cat_window_counts(num_cats, 0);
        for (const auto& txn : transactions_) {
            if (txn->start_timestamp >= t_start && txn->start_timestamp <= t_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_window_counts[c]++;
                }
            }
        }

        bool all_sufficient = true;
        for (size_t c = 0; c < num_cats; ++c) {
            if (cat_window_counts[c] < kMinTxnsPerCategoryInStabilityWindow) {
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
        for (const auto& txn : transactions_) {
            if (txn->start_timestamp <= t_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_txn_starts[c].push_back(txn->start_timestamp);
                }
            }
        }

        double new_t_start = t_start;

        for (size_t c = 0; c < num_cats; ++c) {
            if (cat_window_counts[c] >= kMinTxnsPerCategoryInStabilityWindow) continue;

            auto& starts = cat_txn_starts[c];
            if (starts.empty()) continue;
            std::sort(starts.begin(), starts.end());

            if (starts.size() >= kMinTxnsPerCategoryInStabilityWindow) {
                double req_start = starts[starts.size() - kMinTxnsPerCategoryInStabilityWindow];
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
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return true;

        std::vector<size_t> cat_counts(num_cats, 0);
        for (const auto& txn : transactions_) {
            if (txn->start_timestamp >= window_start && txn->start_timestamp <= window_end) {
                size_t c = txn->category_index;
                if (c < num_cats) {
                    cat_counts[c]++;
                }
            }
        }

        for (size_t c = 0; c < num_cats; ++c) {
            if (workload.categories[c].second > 0.0 && cat_counts[c] < min_count) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Executes the discrete event simulation.
     */
    SimulationResult Run() {
        double next_check_time_ms = check_interim_time_ms;
        bool is_saturated = false;
        bool is_converged = false;
        double t_start = 0.0;
        double t_end = 0.0;
        bool stopped = false;

        if (events_.empty() && current_time_ == 0.0) {
            events_.push(Event{current_time_, EventType::TxnArrival, nullptr});
        }

        while (!events_.empty()) {
            if (current_time_ >= max_simulation_time_cutoff_ms) {
                double t_comp = GetTCompletedUpTo();
                t_end = t_comp;
                t_start = std::max(0.0, t_comp - stability_interval_ms);
                t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
                stopped = true;
                is_saturated = false;
                is_converged = false;
                break;
            }

            Event event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

            if (current_time_ >= next_check_time_ms) {
                // 1. Abort Rate Saturation Check (over last check_abort_rate_saturation_ms before t_resolved)
                double t_res = GetTResolvedUpTo();
                if (t_res >= check_abort_rate_saturation_ms) {
                    double sat_start = t_res - check_abort_rate_saturation_ms;
                    if (CheckAbortRateSaturation(sat_start, t_res)) {
                        is_saturated = true;
                        is_converged = false;
                        t_start = 0.0;
                        t_end = current_time_;
                        stopped = true;
                        std::cout << "[SATURATION] Abort rate > 0.99 over last " << check_abort_rate_saturation_ms 
                                  << "ms (up to t_resolved = " << t_res << "ms) at simulation time " 
                                  << current_time_ << "ms. Stopping simulation.\n";
                        break;
                    }
                }

                // 2. Stability Check (over last stability_interval_ms before t_completed)
                double t_comp = GetTCompletedUpTo();
                if (t_comp >= stability_interval_ms) {
                    double stab_start = std::max(0.0, t_comp - stability_interval_ms);
                    stab_start = GetAdjustedTStartForMinTxnCount(stab_start, t_comp);
                    bool has_enough_txns = HasEnoughTxnsPerCategory(stab_start, t_comp, kMinTxnsPerCategoryInStabilityWindow);
                    bool increasing = CheckStabilityTrends(stab_start, t_comp);

                    if (!has_enough_txns || increasing) {
                        next_check_time_ms += check_interim_time_ms;
                    } else {
                        // Reached stability
                        is_saturated = false;
                        is_converged = true;
                        t_end = t_comp;
                        t_start = stab_start;
                        stopped = true;
                        std::cout << "[STABLE] Simulation reached stability at " << current_time_ 
                                  << "ms. Window: [" << t_start << ", " << t_end << "]ms.\n";
                        break;
                    }
                } else {
                    next_check_time_ms += check_interim_time_ms;
                }
            }

            if (event.txn && event.txn->is_aborted) {
                continue;
            }

            switch (event.type) {
                case EventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    // Schedule next transaction arrival based on TxnPerSecond
                    double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                    events_.push(Event{current_time_ + inter_arrival_ms, EventType::TxnArrival, nullptr});

                    // First phase: put transaction into NoLocks Phase 1
                    double remote_delay = (txn->is_sent_remotely ? 0.5 * workload.kWRTTMs : 0.0);
                    events_.push(Event{
                        current_time_ + txn->category.no_locks_1_latency_ms + remote_delay,
                        EventType::NoLocksPhase1Done,
                        txn
                    });
                    break;
                }

                case EventType::NoLocksPhase1Done: {
                    auto txn = event.txn;
                    if (!txn || txn->is_aborted) break;

                    // Request all read locks of the transaction
                    if (txn->read_keys.empty()) {
                        events_.push(Event{
                            current_time_ + txn->category.read_only_locks_latency_ms,
                            EventType::ReadPhaseDone,
                            txn
                        });
                    } else {
                        for (const auto& key : txn->read_keys) {
                            if (txn->is_aborted) break;
                            auto res = locking_system.RequestLock(txn, key, false);
                            ProcessGrantResult(res);
                        }
                    }
                    break;
                }

                case EventType::ReadPhaseDone: {
                    auto txn = event.txn;
                    if (!txn || txn->is_aborted) break;

                    // Request all write locks of the transaction
                    if (txn->write_keys.empty()) {
                        events_.push(Event{
                            current_time_ + txn->category.read_write_locks_latency_ms,
                            EventType::WritePhaseDone,
                            txn
                        });
                    } else {
                        for (const auto& key : txn->write_keys) {
                            if (txn->is_aborted) break;
                            auto res = locking_system.RequestLock(txn, key, true);
                            ProcessGrantResult(res);
                        }
                    }
                    break;
                }

                case EventType::WritePhaseDone: {
                    auto txn = event.txn;
                    if (!txn || txn->is_aborted) break;

                    txn->end_timestamp = current_time_;
                    auto res = locking_system.ReleaseLocks(txn);
                    ProcessGrantResult(res);
                    break;
                }
            }
        }

        if (!stopped) {
            double t_comp = GetTCompletedUpTo();
            t_end = t_comp;
            t_start = std::max(0.0, t_comp - stability_interval_ms);
            t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
            is_saturated = false;
            is_converged = false;
        }

        return ComputeResult(t_start, t_end, is_saturated, is_converged);
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<Transaction>> transactions_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;

    /// Total transaction aborts over the whole run, matching Cockroach's counter.
    /// 2PL uses wound-wait, which *prevents* deadlocks rather than detecting
    /// them, so its deadlock-abort count is always 0.
    size_t total_aborts_count_{0};

    void ProcessGrantResult(const LockGrantResult& result) {
        std::set<std::shared_ptr<Transaction>> processed_aborts;
        for (const auto& ab : result.aborted_txns) {
            if (!ab || processed_aborts.count(ab) > 0) continue;
            processed_aborts.insert(ab);

            total_aborts_count_++;
            ab->is_aborted = true;
            if (workload.restart_aborted_txns) {
                auto new_txn = std::make_shared<Transaction>(
                    ab->txn_id,
                    ab->category,
                    ab->read_keys,
                    ab->write_keys,
                    ab->start_timestamp,
                    ab->category_index,
                    ab->is_sent_remotely
                );
                new_txn->attempt_count = ab->attempt_count + 1;

                auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                if (it != transactions_.end()) {
                    *it = new_txn;
                } else {
                    transactions_.push_back(new_txn);
                }

                double remote_delay = (new_txn->is_sent_remotely ? 1.0 * workload.kWRTTMs : 0.0);
                events_.push(Event{
                    current_time_ + new_txn->category.no_locks_1_latency_ms + remote_delay,
                    EventType::NoLocksPhase1Done,
                    new_txn
                });
            }
        }
        for (const auto& r_txn : result.read_ready_txns) {
            if (!r_txn->is_aborted) {
                events_.push(Event{
                    current_time_ + r_txn->category.read_only_locks_latency_ms,
                    EventType::ReadPhaseDone,
                    r_txn
                });
            }
        }
        for (const auto& w_txn : result.write_ready_txns) {
            if (!w_txn->is_aborted) {
                events_.push(Event{
                    current_time_ + w_txn->category.read_write_locks_latency_ms,
                    EventType::WritePhaseDone,
                    w_txn
                });
            }
        }
    }

    SimulationResult ComputeResult(double t_start, double t_end, bool is_saturated, bool is_converged) const {
        double t_completed = GetTCompletedUpTo();
        double t_resolved = GetTResolvedUpTo();
        SimulationResult result(current_time_,
                                 transactions_.size(),
                                 workload.restart_aborted_txns,
                                 t_start,
                                 t_end,
                                 workload.kTxnPerSecond,
                                 workload.categories,
                                 is_saturated,
                                 is_converged,
                                 t_completed,
                                 t_resolved,
                                 total_aborts_count_,
                                 /*deadlock_aborts_count=*/0);

        for (const auto& txn : transactions_) {
            result.Record(txn, txn->start_timestamp);
        }

        result.FinalizeAnalysis();

        return result;
    }
};

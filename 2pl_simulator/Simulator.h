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

/// Multiplier applied to maximum average category latency to determine minimum simulation duration.
constexpr double kMinSimulationDurationLatencyMultiplier = 50.0;

/// Multiplier applied to maximum average category latency to determine warm-up duration (t_start).
constexpr double kWarmUpLatencyMultiplier = 3.0;

/// Minimum required completed transactions per category before evaluating latency-based simulation extension.
constexpr size_t kMinCompletedTxnsPerCategory = 5;

/// Minimum target duration (in ms) for which dispatched transactions must all complete (5s).
constexpr double kMinTargetDispatchedDurationMs = 5000.0;

/// Maximum simulation wall-clock time limit (in ms) before forcing an early exit (100s).
constexpr double kMaxSimulationTimeCutoffMs = 100000.0;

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

    /**
     * @brief Constructs a Simulator for the given workload.
     * @param wl Workload specification containing categories, arrival rates, and database schema.
     */
    Simulator(const Workload& wl)
        : workload(wl), locking_system(wl.db) {}

    /**
     * @brief Gets the current virtual simulation clock time.
     * @return Current simulation timestamp in milliseconds.
     */
    double GetCurrentTime() const { return current_time_; }

    /**
     * @brief Gets the list of all generated transactions in the simulation.
     * @return Vector of transaction pointers.
     */
    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const { return transactions_; }

    /**
     * @brief Executes the discrete event simulation.
     *
     * Processes transaction arrival, lock request, and lock release events in chronological order.
     * The simulation runs until all transactions dispatched in the first 5s (5000ms) are completed,
     * at least kMinCompletedTxnsPerCategory transactions have completed per category, and total duration
     * is at least 50 times the maximum category average latency (or 100s maximum cutoff).
     *
     * @return SimulationResult object containing comprehensive statistics and convergence status.
     */
    SimulationResult Run() {
        double end_simulation_time = std::max(workload.min_simulation_duration_ms, kMinTargetDispatchedDurationMs);

        if (events_.empty() && current_time_ == 0.0) {
            events_.push(Event{current_time_, EventType::TxnArrival, nullptr});
        }

        while (!events_.empty()) {
            if (current_time_ > kMaxSimulationTimeCutoffMs) {
                break;
            }

            if (events_.top().timestamp > end_simulation_time) {
                current_time_ = end_simulation_time;

                if (!AreFirstNSecondsTxnsCompleted(kMinTargetDispatchedDurationMs)) {
                    end_simulation_time += 500.0;
                    continue;
                }

                if (!HasMinCompletedTxnsPerCategory(kMinCompletedTxnsPerCategory)) {
                    end_simulation_time += 500.0;
                    continue;
                }

                double max_avg_latency = GetCurrentMaxAvgLatency();
                double required_duration = std::max(kMinTargetDispatchedDurationMs, kMinSimulationDurationLatencyMultiplier * max_avg_latency);
                if (end_simulation_time >= required_duration) {
                    break;
                }
                end_simulation_time = required_duration;
            }

            Event event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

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
                    events_.push(Event{
                        current_time_ + txn->category.no_locks_1_latency_ms,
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

        std::cout << "Results obtained, computing stats" << std::endl;

        return ComputeResult();
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<Transaction>> transactions_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;

    /**
     * @brief Processes lock grant and abort results returned by the LockingSystem.
     *
     * Handles aborted transactions (rescheduling immediately if restart_aborted_txns is enabled),
     * and schedules execution of read and write phases for ready transactions.
     *
     * @param result Lock grant result structure containing ready and aborted transaction sets.
     */
    void ProcessGrantResult(const LockGrantResult& result) {
        std::set<std::shared_ptr<Transaction>> processed_aborts;
        for (const auto& ab : result.aborted_txns) {
            if (!ab || processed_aborts.count(ab) > 0) continue;
            processed_aborts.insert(ab);

            ab->is_aborted = true;
            if (workload.restart_aborted_txns) {
                auto new_txn = std::make_shared<Transaction>(
                    ab->txn_id,
                    ab->category,
                    ab->read_keys,
                    ab->write_keys,
                    ab->start_timestamp,
                    ab->category_index
                );
                new_txn->attempt_count = ab->attempt_count + 1;

                auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                if (it != transactions_.end()) {
                    *it = new_txn;
                } else {
                    transactions_.push_back(new_txn);
                }

                events_.push(Event{
                    current_time_ + new_txn->category.no_locks_1_latency_ms,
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

    bool AreFirstNSecondsTxnsCompleted(double duration_ms) const {
        if (current_time_ < duration_ms) return false;

        for (const auto& txn : transactions_) {
            if (txn->start_timestamp <= duration_ms) {
                bool is_in_flight = (!txn->is_aborted && !txn->end_timestamp.has_value());
                if (is_in_flight) {
                    return false;
                }
            }
        }
        return true;
    }

    bool HasMinCompletedTxnsPerCategory(size_t min_count = kMinCompletedTxnsPerCategory) const {
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return true;

        std::vector<size_t> counts(num_cats, 0);
        for (const auto& txn : transactions_) {
            if (!txn->is_aborted && txn->end_timestamp.has_value()) {
                if (txn->category_index < num_cats) {
                    counts[txn->category_index]++;
                }
            }
        }

        for (size_t c = 0; c < num_cats; ++c) {
            if (counts[c] < min_count) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Calculates the maximum average latency across all transaction categories for completed transactions.
     * @return Maximum average latency in milliseconds, or 0.0 if no transactions have completed.
     */
    double GetCurrentMaxAvgLatency() const {
        size_t num_cats = workload.categories.size();
        if (num_cats == 0) return 0.0;

        std::vector<double> sum_latencies(num_cats, 0.0);
        std::vector<size_t> counts(num_cats, 0);

        for (const auto& txn : transactions_) {
            if (!txn->is_aborted && txn->end_timestamp.has_value()) {
                if (txn->category_index < num_cats) {
                    sum_latencies[txn->category_index] += (txn->end_timestamp.value() - txn->start_timestamp);
                    counts[txn->category_index]++;
                }
            }
        }

        double max_avg = 0.0;
        for (size_t i = 0; i < num_cats; ++i) {
            if (counts[i] > 0) {
                double avg = sum_latencies[i] / static_cast<double>(counts[i]);
                if (avg > max_avg) {
                    max_avg = avg;
                }
            }
        }
        return max_avg;
    }

    /**
     * @brief Computes simulation statistics, category-level analysis results, and convergence status.
     *
     * This function performs the following steps:
     * 1. Summarizes high-level simulation metrics (total time, generated transactions, workload configuration).
     * 2. Iterates over all generated transactions to compute per-category counts (completed, aborted, in-flight),
     *    end-to-end latencies (using original start timestamps), per-attempt abort statistics, and raw data points.
     * 3. Calculates the steady-state evaluation window [t_start, t_end]:
     *    - t_end: Set before the earliest in-flight transaction start time to exclude incomplete transactions.
     *    - t_start: Set after warm-up phase (kWarmUpLatencyMultiplier * maximum category average latency).
     * 4. Filters data points within [t_start, t_end], aggregates them into 100ms time buckets, and performs
     *    linear regression significance testing on latency and 1st-attempt abort rate trends.
     * 5. Sets overall simulation convergence status (is_converged = true if no category exhibits an upward trend).
     *
     * @return SimulationResult containing detailed metrics and performance analysis.
     */
    SimulationResult ComputeResult() const {
        double earliest_in_flight_start_time = std::numeric_limits<double>::infinity();
        bool has_in_flight = false;

        for (const auto& txn : transactions_) {
            if (!txn->is_aborted && !txn->end_timestamp.has_value()) {
                has_in_flight = true;
                if (txn->start_timestamp < earliest_in_flight_start_time) {
                    earliest_in_flight_start_time = txn->start_timestamp;
                }
            }
        }

        double t_end = has_in_flight ? (earliest_in_flight_start_time - 1.0) : current_time_;
        double max_avg_latency = GetCurrentMaxAvgLatency();
        double t_start = kWarmUpLatencyMultiplier * max_avg_latency;
        if (t_start >= t_end && t_end > 0.0) {
            t_start = 0.5 * t_end;
        }

        SimulationResult result(current_time_,
                                 transactions_.size(),
                                 workload.restart_aborted_txns,
                                 t_start,
                                 t_end,
                                 workload.kTxnPerSecond,
                                 workload.categories);

        for (const auto& txn : transactions_) {
            result.Record(txn);
        }

        result.FinalizeAnalysis();

        return result;
    }
};

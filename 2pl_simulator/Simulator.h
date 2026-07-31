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
struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
    int attempt_count{1};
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
     * The simulation runs for at least workload.min_simulation_duration_ms and until the total duration
     * is at least kMinSimulationDurationLatencyMultiplier (50.0) times the maximum category average latency.
     *
     * @return SimulationResult object containing comprehensive statistics and convergence status.
     */
    SimulationResult Run() {
        double end_simulation_time = workload.min_simulation_duration_ms;

        if (events_.empty() && current_time_ == 0.0) {
            events_.push(Event{current_time_, EventType::TxnArrival, nullptr, 1});
        }

        while (!events_.empty()) {
            if (events_.top().timestamp > end_simulation_time) {
                current_time_ = end_simulation_time;
                double max_avg_latency = GetCurrentMaxAvgLatency();
                double required_duration = std::max(workload.min_simulation_duration_ms, kMinSimulationDurationLatencyMultiplier * max_avg_latency);
                if (end_simulation_time >= required_duration) {
                    break;
                }
                end_simulation_time = required_duration;
            }

            Event event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

            if (event.txn && (event.txn->is_aborted || event.attempt_count != event.txn->attempt_count)) {
                continue;
            }

            switch (event.type) {
                case EventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    // Schedule next transaction arrival based on TxnPerSecond
                    double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                    events_.push(Event{current_time_ + inter_arrival_ms, EventType::TxnArrival, nullptr, 1});

                    // First phase: put transaction into NoLocks Phase 1
                    events_.push(Event{
                        current_time_ + txn->category.no_locks_1_latency_ms,
                        EventType::NoLocksPhase1Done,
                        txn,
                        txn->attempt_count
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
                            txn,
                            txn->attempt_count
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
                            txn,
                            txn->attempt_count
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
                ab->is_aborted = false;
                ab->attempt_count++;
                ab->read_keys_to_acquire_count_ = static_cast<int>(ab->read_keys.size());
                ab->write_keys_to_acquire_count_ = static_cast<int>(ab->write_keys.size());
                events_.push(Event{
                    current_time_ + ab->category.no_locks_1_latency_ms,
                    EventType::NoLocksPhase1Done,
                    ab,
                    ab->attempt_count
                });
            }
        }
        for (const auto& r_txn : result.read_ready_txns) {
            if (!r_txn->is_aborted) {
                events_.push(Event{
                    current_time_ + r_txn->category.read_only_locks_latency_ms,
                    EventType::ReadPhaseDone,
                    r_txn,
                    r_txn->attempt_count
                });
            }
        }
        for (const auto& w_txn : result.write_ready_txns) {
            if (!w_txn->is_aborted) {
                events_.push(Event{
                    current_time_ + w_txn->category.read_write_locks_latency_ms,
                    EventType::WritePhaseDone,
                    w_txn,
                    w_txn->attempt_count
                });
            }
        }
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
        SimulationResult result;
        result.total_simulation_time_ms = current_time_;
        result.total_generated_txns = transactions_.size();
        result.restart_aborted_txns = workload.restart_aborted_txns;

        size_t num_cats = workload.categories.size();
        result.category_results.resize(num_cats);
        for (size_t i = 0; i < num_cats; ++i) {
            result.category_results[i].category_index = i;
            result.category_results[i].category = workload.categories[i].first;
            result.category_results[i].weight = workload.categories[i].second;
        }

        double earliest_in_flight_start_time = std::numeric_limits<double>::infinity();
        bool has_in_flight = false;

        for (const auto& txn : transactions_) {
            size_t cat_idx = txn->category_index;
            if (cat_idx >= num_cats) continue;

            auto& res = result.category_results[cat_idx];
            res.total_count++;

            int max_attempt = txn->attempt_count;
            for (int a = 1; a < max_attempt; ++a) {
                res.attempt_stats[a].total_attempts++;
                res.attempt_stats[a].aborted_attempts++;
            }

            if (txn->is_aborted) {
                res.attempt_stats[max_attempt].total_attempts++;
                res.attempt_stats[max_attempt].aborted_attempts++;
                result.total_aborted_txns++;
            } else if (txn->end_timestamp.has_value()) {
                res.attempt_stats[max_attempt].total_attempts++;
                res.completed_count++;
                result.total_completed_txns++;
                double latency = txn->end_timestamp.value() - txn->start_timestamp;
                res.completed_datapoints.push_back(DataPoint{txn->start_timestamp, latency});
            } else {
                res.in_flight_count++;
                result.total_in_flight_txns++;
                has_in_flight = true;
                if (txn->start_timestamp < earliest_in_flight_start_time) {
                    earliest_in_flight_start_time = txn->start_timestamp;
                }
            }

            // 1st attempt abort data point for trend test (1.0 if 1st attempt aborted, 0.0 if completed on 1st attempt)
            if (txn->attempt_count > 1 || txn->is_aborted) {
                res.attempt_1_txn_abort_datapoints.push_back(DataPoint{txn->start_timestamp, 1.0});
            } else if (txn->end_timestamp.has_value()) {
                res.attempt_1_txn_abort_datapoints.push_back(DataPoint{txn->start_timestamp, 0.0});
            }
        }

        double t_end = has_in_flight ? (earliest_in_flight_start_time - 1.0) : current_time_;

        double max_avg_latency = 0.0;
        for (const auto& cat_res : result.category_results) {
            double cat_avg = cat_res.GetAverageLatencyMs();
            if (cat_avg > max_avg_latency) {
                max_avg_latency = cat_avg;
            }
        }
        double t_start = kWarmUpLatencyMultiplier * max_avg_latency;

        result.t_start = t_start;
        result.t_end = t_end;

        bool any_increasing_trend = false;
        for (size_t i = 0; i < num_cats; ++i) {
            auto& res = result.category_results[i];

            std::vector<DataPoint> filtered_latency;
            filtered_latency.reserve(res.completed_datapoints.size());
            for (const auto& pt : res.completed_datapoints) {
                if (pt.timestamp >= t_start && pt.timestamp <= t_end) {
                    filtered_latency.push_back(pt);
                }
            }

            std::vector<DataPoint> filtered_abort;
            filtered_abort.reserve(res.attempt_1_txn_abort_datapoints.size());
            for (const auto& pt : res.attempt_1_txn_abort_datapoints) {
                if (pt.timestamp >= t_start && pt.timestamp <= t_end) {
                    filtered_abort.push_back(pt);
                }
            }

            auto bucketed_latency = aggregate_into_time_buckets(filtered_latency, 100.0);
            res.is_latency_increasing_trend = is_significantly_increasing_time_aware(bucketed_latency);

            auto bucketed_abort = aggregate_into_time_buckets(filtered_abort, 100.0);
            res.is_abort_rate_increasing_trend = is_significantly_increasing_time_aware(bucketed_abort);

            if (res.is_latency_increasing_trend || res.is_abort_rate_increasing_trend) {
                any_increasing_trend = true;
            }
        }

        result.is_converged = !any_increasing_trend;
        return result;
    }
};

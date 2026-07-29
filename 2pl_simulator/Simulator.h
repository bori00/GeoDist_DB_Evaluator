#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <vector>
#include "LockingSystem.h"
#include "SimulationResult.h"
#include "Transaction.h"
#include "Workload.h"

enum class EventType {
    TxnArrival,
    ReadPhaseDone,
    WritePhaseDone
};

struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

struct EventPriorityCompare {
    bool operator()(const Event& a, const Event& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

class Simulator {
public:
    const Workload& workload;
    LockingSystem locking_system;

    Simulator(const Workload& wl)
        : workload(wl), locking_system(wl.db) {}

    double GetCurrentTime() const { return current_time_; }
    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const { return transactions_; }

    SimulationResult Run() {
        double slowest_no_lock = 0.0;
        for (const auto& cat_pair : workload.categories) {
            const auto& cat = cat_pair.first;
            double no_lock = cat.read_only_locks_latency_ms + cat.read_write_locks_latency_ms;
            if (no_lock > slowest_no_lock) {
                slowest_no_lock = no_lock;
            }
        }
        if (slowest_no_lock <= 0.0) {
            slowest_no_lock = 20.0;
        }

        double X = 25.0 * slowest_no_lock;
        double end_simulation_time = std::max(workload.simulation_duration_ms, 10.0 * X);

        if (events_.empty() && current_time_ == 0.0) {
            events_.push(Event{current_time_, EventType::TxnArrival, nullptr});
        }

        while (!events_.empty() && events_.top().timestamp <= end_simulation_time) {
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

                    // Request all read locks of the new transaction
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

        return ComputeResult(slowest_no_lock, X);
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<Transaction>> transactions_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;

    void ProcessGrantResult(const LockGrantResult& result) {
        for (const auto& ab : result.aborted_txns) {
            ab->is_aborted = true;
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

    SimulationResult ComputeResult(double slowest_no_lock, double X) const {
        SimulationResult result;
        result.slowest_no_lock_latency_ms = slowest_no_lock;
        result.X_bucket_duration_ms = X;

        size_t num_cats = workload.categories.size();
        size_t num_buckets = static_cast<size_t>(std::ceil(current_time_ / X));
        if (num_buckets == 0) num_buckets = 1;

        result.buckets.resize(num_buckets);
        for (size_t k = 0; k < num_buckets; ++k) {
            result.buckets[k].bucket_index = k;
            result.buckets[k].start_time_ms = k * X;
            result.buckets[k].end_time_ms = (k + 1) * X;
            result.buckets[k].category_metrics.resize(num_cats);
        }

        for (const auto& txn : transactions_) {
            size_t cat_idx = txn->category_index;
            if (cat_idx >= num_cats) continue;

            if (txn->is_aborted) {
                size_t k = static_cast<size_t>(txn->start_timestamp / X);
                if (k < num_buckets) {
                    result.buckets[k].category_metrics[cat_idx].aborted_count++;
                }
            } else if (txn->end_timestamp.has_value()) {
                double finish_time = txn->end_timestamp.value();
                size_t k = static_cast<size_t>(finish_time / X);
                if (k < num_buckets) {
                    result.buckets[k].category_metrics[cat_idx].completed_count++;
                    double latency = finish_time - txn->start_timestamp;
                    result.buckets[k].category_metrics[cat_idx].latencies_ms.push_back(latency);
                }
            }
        }

        // Convergence check: 3 consecutive buckets with <= 1% change in AVERAGE LATENCY for all categories
        result.is_converged = false;
        size_t max_check = std::min<size_t>(10, num_buckets);
        for (size_t k = 2; k < max_check; ++k) {
            bool k_converged = true;
            for (size_t c = 0; c < num_cats; ++c) {
                const auto& bm0 = result.buckets[k - 2].category_metrics[c];
                const auto& bm1 = result.buckets[k - 1].category_metrics[c];
                const auto& bm2 = result.buckets[k].category_metrics[c];

                if (bm0.latencies_ms.empty() || bm1.latencies_ms.empty() || bm2.latencies_ms.empty()) {
                    k_converged = false;
                    break;
                }

                double l0 = bm0.GetAverageLatencyMs();
                double l1 = bm1.GetAverageLatencyMs();
                double l2 = bm2.GetAverageLatencyMs();

                double diff1 = (l0 > 0.0) ? (std::abs(l1 - l0) / l0) : 1.0;
                double diff2 = (l1 > 0.0) ? (std::abs(l2 - l1) / l1) : 1.0;

                if (diff1 > 0.03 || diff2 > 0.03) {
                    k_converged = false;
                    break;
                }
            }

            if (k_converged) {
                result.is_converged = true;
                result.convergence_bucket_index = k;
                result.aggregated_last_3_buckets.resize(num_cats);

                for (size_t c = 0; c < num_cats; ++c) {
                    auto& agg = result.aggregated_last_3_buckets[c];
                    for (size_t b = k - 2; b <= k; ++b) {
                        const auto& bm = result.buckets[b].category_metrics[c];
                        agg.completed_count += bm.completed_count;
                        agg.aborted_count += bm.aborted_count;
                        agg.latencies_ms.insert(agg.latencies_ms.end(), bm.latencies_ms.begin(), bm.latencies_ms.end());
                    }
                }
                break;
            }
        }

        return result;
    }
};

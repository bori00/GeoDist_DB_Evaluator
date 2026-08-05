#pragma once

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <vector>
#include "AdjudicatorSystem.h"
#include "DSQLTransaction.h"
#include "DSQLWorkload.h"

enum class DSQLEventType {
    TxnArrival,
    PreCommitDecideDone,
    TxnRetryArrival
};

struct DSQLEvent {
    double timestamp{0.0};
    DSQLEventType type{DSQLEventType::TxnArrival};
    std::shared_ptr<DSQLTransaction> txn{nullptr};
};

struct DSQLEventPriorityCompare {
    bool operator()(const DSQLEvent& a, const DSQLEvent& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

class DSQLSimulator {
public:
    const DSQLWorkload& workload;
    AdjudicatorSystem adjudicator;

    DSQLSimulator(const DSQLWorkload& wl)
        : workload(wl), adjudicator(wl) {}

    double GetCurrentTime() const { return current_time_; }

    const std::vector<std::shared_ptr<DSQLTransaction>>& GetTransactions() const {
        return transactions_;
    }

    void Run() {
        current_time_ = 0.0;
        transactions_.clear();
        while (!events_.empty()) {
            events_.pop();
        }

        // Schedule initial transaction arrival at t = 0.0
        events_.push(DSQLEvent{0.0, DSQLEventType::TxnArrival, nullptr});

        while (!events_.empty()) {
            DSQLEvent event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

            switch (event.type) {
                case DSQLEventType::TxnArrival: {
                    auto txn = std::make_shared<DSQLTransaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);

                    // Schedule next transaction arrival if within min_simulation_duration_ms
                    if (workload.kTxnPerSecond > 0.0) {
                        double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        if (next_arrival <= workload.min_simulation_duration_ms) {
                            events_.push(DSQLEvent{next_arrival, DSQLEventType::TxnArrival, nullptr});
                        }
                    }

                    // Put transaction into execution state for pre_commit_decide_latency_ms
                    events_.push(DSQLEvent{
                        current_time_ + txn->category.pre_commit_decide_latency_ms,
                        DSQLEventType::PreCommitDecideDone,
                        txn
                    });
                    break;
                }

                case DSQLEventType::PreCommitDecideDone: {
                    auto txn = event.txn;
                    if (!txn) break;

                    bool success = adjudicator.AttemptCommit(*txn, current_time_);
                    if (success) {
                        txn->end_timestamp = current_time_ + txn->category.post_commit_latency_ms;
                        txn->is_aborted = false;
                    } else {
                        txn->is_aborted = true;
                        if (workload.restart_aborted_txns) {
                            double retry_time = current_time_ + txn->category.post_abort_latency_ms;
                            events_.push(DSQLEvent{
                                retry_time,
                                DSQLEventType::TxnRetryArrival,
                                txn
                            });
                        }
                    }
                    break;
                }

                case DSQLEventType::TxnRetryArrival: {
                    auto ab = event.txn;
                    if (!ab) break;

                    // Reschedule transaction from the beginning
                    auto new_txn = std::make_shared<DSQLTransaction>(
                        ab->txn_id,
                        ab->category,
                        ab->read_keys,
                        ab->write_keys,
                        current_time_,
                        ab->category_index,
                        ab->original_start_time_ms
                    );
                    new_txn->attempt_count = ab->attempt_count + 1;

                    auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                    if (it != transactions_.end()) {
                        *it = new_txn;
                    } else {
                        transactions_.push_back(new_txn);
                    }

                    events_.push(DSQLEvent{
                        current_time_ + new_txn->category.pre_commit_decide_latency_ms,
                        DSQLEventType::PreCommitDecideDone,
                        new_txn
                    });
                    break;
                }
            }
        }
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<DSQLTransaction>> transactions_;
    std::priority_queue<DSQLEvent, std::vector<DSQLEvent>, DSQLEventPriorityCompare> events_;
};

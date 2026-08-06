#pragma once

#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <vector>
#include "SSIManager.h"
#include "Workload.h"

enum class SSIEventType {
    TxnArrival,
    ReadLocksPhase,
    WriteLocksPhase,
    CommitPhase,
    DurableCommitDone,
    TxnRetryArrival
};

struct SSIEvent {
    double timestamp{0.0};
    SSIEventType type{SSIEventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

struct SSIEventPriorityCompare {
    bool operator()(const SSIEvent& a, const SSIEvent& b) const {
        return a.timestamp > b.timestamp;
    }
};

class SSISimulator {
public:
    const Workload& workload;
    SSIManager ssi_manager;

    SSISimulator(const Workload& wl)
        : workload(wl), ssi_manager(wl.db) {}

    double GetCurrentTime() const { return current_time_; }

    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const {
        return transactions_;
    }

    void Run() {
        current_time_ = 0.0;
        transactions_.clear();
        initial_txns_.clear();

        while (!events_.empty()) {
            events_.pop();
        }

        // Schedule initial arrival at t = 0.0
        events_.push(SSIEvent{0.0, SSIEventType::TxnArrival, nullptr});

        while (!events_.empty()) {
            SSIEvent event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

            if (event.type != SSIEventType::TxnArrival && event.type != SSIEventType::TxnRetryArrival) {
                if (!event.txn || event.txn->status == TxnStatus::ABORTED) {
                    continue;
                }
            }

            switch (event.type) {
                case SSIEventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    initial_txns_.push_back(txn);

                    if (workload.kTxnPerSecond > 0.0) {
                        double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        if (next_arrival <= workload.min_simulation_duration_ms) {
                            events_.push(SSIEvent{next_arrival, SSIEventType::TxnArrival, nullptr});
                        }
                    }

                    double half_read_time = workload.read_time_ms / 2.0;
                    events_.push(SSIEvent{current_time_ + half_read_time, SSIEventType::ReadLocksPhase, txn});
                    break;
                }

                case SSIEventType::ReadLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.readRequest(txn);

                    if (txn->status != TxnStatus::ABORTED) {
                        double delay = (workload.read_time_ms / 2.0) + workload.compute_time_ms;
                        events_.push(SSIEvent{current_time_ + delay, SSIEventType::WriteLocksPhase, txn});
                    }
                    break;
                }

                case SSIEventType::WriteLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.writeRequest(txn);

                    if (txn->status != TxnStatus::ABORTED) {
                        events_.push(SSIEvent{current_time_ + 1.0, SSIEventType::CommitPhase, txn});
                    }
                    break;
                }

                case SSIEventType::CommitPhase: {
                    auto txn = event.txn;
                    auto aborted_txns = ssi_manager.commitRequest(txn);

                    for (const auto& ab : aborted_txns) {
                        if (ab) {
                            ScheduleRetry(ab);
                        }
                    }

                    if (txn->status == TxnStatus::PREPARED) {
                        events_.push(SSIEvent{current_time_ + workload.write_time_ms, SSIEventType::DurableCommitDone, txn});
                    }
                    break;
                }

                case SSIEventType::DurableCommitDone: {
                    auto txn = event.txn;
                    if (txn->status == TxnStatus::PREPARED) {
                        txn->status = TxnStatus::COMMITTED;
                        txn->end_timestamp = current_time_;
                    }
                    break;
                }

                case SSIEventType::TxnRetryArrival: {
                    auto ab = event.txn;
                    if (!ab) break;

                    auto new_txn = std::make_shared<Transaction>(
                        ab->txn_id,
                        ab->category,
                        ab->read_keys,
                        ab->write_keys,
                        current_time_,
                        ab->category_index,
                        ab->original_start_time_ms
                    );
                    new_txn->attempt_count = ab->attempt_count + 1;

                    transactions_.push_back(new_txn);

                    double half_read_time = workload.read_time_ms / 2.0;
                    events_.push(SSIEvent{current_time_ + half_read_time, SSIEventType::ReadLocksPhase, new_txn});
                    break;
                }
            }
        }
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<Transaction>> transactions_;
    std::vector<std::shared_ptr<Transaction>> initial_txns_;
    std::priority_queue<SSIEvent, std::vector<SSIEvent>, SSIEventPriorityCompare> events_;

    void ScheduleRetry(const std::shared_ptr<Transaction>& txn) {
        if (!txn || !workload.restart_aborted_txns) return;

        txn->status = TxnStatus::ABORTED;
        txn->is_aborted = true;

        double retry_time = current_time_ + 1.0;
        events_.push(SSIEvent{retry_time, SSIEventType::TxnRetryArrival, txn});
    }
};

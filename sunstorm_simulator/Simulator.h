#pragma once

#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <set>
#include <vector>
#include "ConcurrencyController.h"
#include "Workload.h"

enum class SunstormEventType {
    TxnArrival,
    RequestRead_Local,
    RequestWrite_Local,
    RequestCommit_Local,
    RequestCommit_Remote,
    Commit
};

struct SunstormEvent {
    double timestamp{0.0};
    SunstormEventType type{SunstormEventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};

    bool operator>(const SunstormEvent& other) const {
        return timestamp > other.timestamp;
    }
};

class Simulator {
public:
    ConcurrencyController& cc;
    Workload& workload;

    std::priority_queue<SunstormEvent, std::vector<SunstormEvent>, std::greater<SunstormEvent>> event_queue;

    Simulator(ConcurrencyController& cc_inst, Workload& wl)
        : cc(cc_inst), workload(wl) {}

    void ScheduleArrival(const std::shared_ptr<Transaction>& txn, double arrival_time) {
        if (!txn) return;
        event_queue.push(SunstormEvent{arrival_time, SunstormEventType::TxnArrival, txn});
    }

    void RescheduleTxn(const std::shared_ptr<Transaction>& old_txn, double t_now) {
        if (!old_txn) return;
        auto new_txn = Transaction::CreateRetryTxn(old_txn, t_now);
        event_queue.push(SunstormEvent{t_now, SunstormEventType::TxnArrival, new_txn});
    }

    void HandleEvent(const SunstormEvent& event) {
        double t_now = event.timestamp;
        auto txn = event.txn;
        if (!txn || txn->status == TxnStatus::ABORTED) return;

        switch (event.type) {
            case SunstormEventType::TxnArrival: {
                double t_read_event = t_now + 0.5 * workload.read_time_ms;
                event_queue.push(SunstormEvent{t_read_event, SunstormEventType::RequestRead_Local, txn});
                break;
            }
            case SunstormEventType::RequestRead_Local: {
                cc.RequestRead_Local(txn, t_now);
                double t_write_event = t_now + 0.5 * workload.read_time_ms + workload.compute_time_ms;
                event_queue.push(SunstormEvent{t_write_event, SunstormEventType::RequestWrite_Local, txn});
                break;
            }
            case SunstormEventType::RequestWrite_Local: {
                cc.RequestWrite_Local(txn, t_now);
                double t_commit_local_event = t_now + 1.0;
                event_queue.push(SunstormEvent{t_commit_local_event, SunstormEventType::RequestCommit_Local, txn});
                break;
            }
            case SunstormEventType::RequestCommit_Local: {
                auto aborted_txns = cc.RequestCommit_Local(txn);

                for (const auto& ab : aborted_txns) {
                    RescheduleTxn(ab, t_now);
                }

                if (txn->status != TxnStatus::ABORTED) {
                    if (!txn->is_multi_region) {
                        cc.Commit(txn, t_now);
                        txn->end_timestamp = t_now + workload.write_time_ms;
                    } else {
                        double t_remote_event = t_now + 0.5 * workload.kWRTTMs;
                        event_queue.push(SunstormEvent{t_remote_event, SunstormEventType::RequestCommit_Remote, txn});
                    }
                }
                break;
            }
            case SunstormEventType::RequestCommit_Remote: {
                auto aborted_txns = cc.RequestCommit_Remote(txn, t_now);

                for (const auto& ab : aborted_txns) {
                    RescheduleTxn(ab, t_now);
                }

                if (txn->status == TxnStatus::PREPARED) {
                    double t_commit_event = t_now + 0.5 * workload.kWRTTMs;
                    event_queue.push(SunstormEvent{t_commit_event, SunstormEventType::Commit, txn});
                }
                break;
            }
            case SunstormEventType::Commit: {
                if (txn->status == TxnStatus::PREPARED) {
                    cc.Commit(txn, t_now);
                    txn->end_timestamp = t_now + workload.write_time_ms;
                }
                break;
            }
        }
    }

    void Step() {
        if (event_queue.empty()) return;
        SunstormEvent event = event_queue.top();
        event_queue.pop();
        HandleEvent(event);
    }

    void RunUntil(double max_time_ms) {
        while (!event_queue.empty() && event_queue.top().timestamp <= max_time_ms) {
            Step();
        }
    }
};

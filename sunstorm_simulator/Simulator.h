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
    RequestWrite_Local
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

#pragma once

#include <queue>
#include <vector>
#include <memory>
#include <cstdint>
#include "ConcurrencyController.h"
#include "Transaction.h"

enum class EventType {
    TXN_DISPATCH,
    REQUEST_READ,
    REQUEST_READ_REFRESH_READ,
    REQUEST_WRITE_INTENT,
    REQUEST_READ_REFRESH_WRITE,
    REQUEST_COMMIT,
    INTENT_RESOLUTION,
    TXN_ABORT
};

struct Event {
    double timestamp_ms{0.0};
    uint64_t event_id{0};
    EventType type{EventType::TXN_DISPATCH};
    TxnPtr txn{nullptr};
    double target_timestamp{0.0};
    uint32_t region_id{0};

    bool operator>(const Event& other) const {
        if (timestamp_ms != other.timestamp_ms) {
            return timestamp_ms > other.timestamp_ms;
        }
        return event_id > other.event_id;
    }
};

struct SimulatorConfig {
    double max_clock_offset_ms{500.0};
    double uncertainty_refresh_latency_ms{15.0};
    double local_read_refresh_latency_ms{6.0};
    double remote_read_refresh_latency_ms{200.0};
    double wrtt_ms{200.0};
    uint32_t seed{42};
};

class Simulator {
private:
    SimulatorConfig config_;
    ConcurrencyController cc_;
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> event_queue_;
    uint64_t next_event_id_{1};
    double current_time_ms_{0.0};

    // Metrics tracking
    uint64_t total_dispatched_txns_{0};
    uint64_t read_phase_success_count_{0};
    uint64_t read_refresh_attempts_{0};
    uint64_t read_refresh_success_count_{0};
    uint64_t write_refresh_attempts_{0};
    uint64_t write_refresh_success_count_{0};
    uint64_t committed_txns_count_{0};
    uint64_t aborted_txns_count_{0};

    void ScheduleEvent(double timestamp_ms, EventType type, const TxnPtr& txn, double target_timestamp = 0.0, uint32_t region_id = 0);
    void HandleStatusChange(const TxnStatusChange& change, double event_time_ms);

public:
    Simulator();
    explicit Simulator(const SimulatorConfig& config);

    // Determines read refresh latency based on transaction read locality (local vs remote)
    double GetReadRefreshLatency(const TxnPtr& txn) const;

    // Add transaction to be dispatched at dispatch_time_ms
    void DispatchTxn(const TxnPtr& txn, double dispatch_time_ms);

    // Run simulation until event queue is empty or max_time_ms is reached
    void Run(double max_time_ms = -1.0);

    // Step simulation: process the single next event in the queue. Returns false if queue is empty.
    bool Step();

    // Queries
    double GetCurrentTimeMs() const { return current_time_ms_; }
    size_t GetQueueSize() const { return event_queue_.size(); }
    uint64_t GetTotalDispatchedTxns() const { return total_dispatched_txns_; }
    uint64_t GetReadPhaseSuccessCount() const { return read_phase_success_count_; }
    uint64_t GetReadRefreshAttempts() const { return read_refresh_attempts_; }
    uint64_t GetReadRefreshSuccessCount() const { return read_refresh_success_count_; }
    uint64_t GetWriteRefreshAttempts() const { return write_refresh_attempts_; }
    uint64_t GetWriteRefreshSuccessCount() const { return write_refresh_success_count_; }
    uint64_t GetCommittedTxnsCount() const { return committed_txns_count_; }
    uint64_t GetAbortedTxnsCount() const { return aborted_txns_count_; }
    ConcurrencyController& GetConcurrencyController() { return cc_; }
};

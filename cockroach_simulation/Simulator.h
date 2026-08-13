#pragma once

#include <queue>
#include <vector>
#include <memory>
#include <cstdint>
#include <random>
#include "ConcurrencyController.h"
#include "Transaction.h"
#include "Workload.h"
#include "SimulationResult.h"

/**
 * @brief Discrete simulation event types for CockroachDB transaction processing lifecycle.
 */
enum class EventType {
    TXN_DISPATCH,                ///< New transaction dispatch / arrival event.
    REQUEST_READ,                ///< Transaction issuing MVCC read requests.
    REQUEST_READ_REFRESH_READ,   ///< Transaction attempting read refresh after encountering a pushed timestamp on read.
    REQUEST_WRITE_INTENT,        ///< Transaction attempting to acquire/store write intents on target key regions.
    REQUEST_READ_REFRESH_WRITE,  ///< Transaction attempting read refresh after encountering write intent conflicts.
    REQUEST_COMMIT,              ///< Transaction entering commit phase.
    INTENT_RESOLUTION,           ///< Finalizing transaction and resolving write intents into permanent MVCC records.
    TXN_ABORT                    ///< Aborting transaction and cleaning up write intents / dependency graph.
};

/**
 * @brief Discrete simulation event stored in the simulator priority queue.
 */
struct Event {
    double timestamp_ms{0.0};    ///< Scheduled simulation time in milliseconds when event triggers.
    uint64_t event_id{0};        ///< Monotonically increasing unique tie-breaker ID for deterministic event order.
    EventType type{EventType::TXN_DISPATCH}; ///< Event type discriminator.
    TxnPtr txn{nullptr};         ///< Pointer to target transaction instance associated with this event.
    double target_timestamp{0.0};///< Target pushed timestamp for read refresh validation events.
    uint32_t region_id{0};       ///< Target database region ID for region-specific write intent requests.

    bool operator>(const Event& other) const {
        if (timestamp_ms != other.timestamp_ms) {
            return timestamp_ms > other.timestamp_ms;
        }
        return event_id > other.event_id;
    }
};

/// Watermark interval in ms for MVCC history garbage collection.
constexpr double kMvccGcWatermarkIntervalMs = 250.0;

/**
 * @brief Core CockroachDB Discrete Event Simulator engine.
 * 
 * Manages the priority queue of simulation events, drives transaction lifecycle transitions,
 * evaluates convergence/saturation stopping criteria, and periodically triggers MVCC garbage collection.
 */
class Simulator {
private:
    Workload workload_;           ///< Workload configuration containing database topology, categories, and rates.
    ConcurrencyController cc_;   ///< Concurrency controller enforcing CockroachDB serializable MVCC and SSI locking.

    /**
     * @brief Priority queue storing scheduled simulation events ordered by ascending timestamp_ms.
     */
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> event_queue_;
    uint64_t next_event_id_{1};
    double current_time_ms_{0.0};
    std::mt19937 rng_;

    /**
     * @brief Vector storing exactly one TxnPtr per logical transaction dispatch.
     *        When a transaction aborts and retries, its entry in this vector is updated in-place
     *        to point to the new retry transaction instance while preserving original_start_timestamp.
     */
    std::vector<TxnPtr> transactions_;

    // Metrics tracking
    uint64_t total_dispatched_txns_{0};
    uint64_t read_phase_success_count_{0};
    uint64_t read_refresh_attempts_{0};
    uint64_t read_refresh_success_count_{0};
    uint64_t write_refresh_attempts_{0};
    uint64_t write_refresh_success_count_{0};
    uint64_t committed_txns_count_{0};
    uint64_t aborted_txns_count_{0};

    double last_mvcc_gc_watermark_ts_{0.0};

    static constexpr double kDefaultMaxSimulationTimeCutoffMs{60000.0};
    double stability_interval_ms{5000.0};
    double check_abort_rate_saturation_ms{5000.0};
    double check_interim_time_ms{1000.0};
    double max_simulation_time_cutoff_ms{kDefaultMaxSimulationTimeCutoffMs};
    size_t kMinTxnsPerCategoryInSaturationWindow{25};
    size_t kMinTxnsPerCategoryInStabilityWindow{20};

    void ScheduleEvent(double timestamp_ms, EventType type, const TxnPtr& txn, double target_timestamp = 0.0, uint32_t region_id = 0);
    void HandleStatusChange(const TxnStatusChange& change, double event_time_ms);
    void CheckAndRunMVCCGarbageCollection();
    void AbortTransaction(const TxnPtr& txn, double event_time_ms);

    /**
     * @brief Computes T_completed_up_to: simulation timestamp up to which ALL initial transaction dispatches
     *        have completed committing. Evaluates original_start_timestamp of in-flight transactions (`!end_timestamp.has_value()`).
     *        Used to define the steady-state stability window [t_start, t_end].
     */
    double GetTCompletedUpTo() const;

    /**
     * @brief Computes T_resolved_up_to: simulation timestamp up to which ALL initial transaction dispatches have had their
     *        1st attempt resolved (either completed OR aborted). Evaluates original_start_timestamp of 1st-attempt active transactions.
     *        Used for gating early abort-rate saturation checks.
     */
    double GetTResolvedUpTo() const;

    /**
     * @brief Checks if 1st-attempt abort rate exceeds 0.99 for any category over at least kMinTxnsPerCategoryInSaturationWindow transactions ending at window_end.
     */
    bool CheckAbortRateSaturation(double default_window_start, double window_end) const;

    /**
     * @brief Checks if any transaction category shows a significantly increasing trend in latency or abort rate over window [window_start, window_end].
     */
    bool CheckStabilityTrends(double window_start, double window_end) const;

    /**
     * @brief Checks if every category with non-zero weight has at least min_count 1st-attempt transactions in [window_start, window_end].
     */
    bool HasEnoughTxnsPerCategory(double window_start, double window_end, size_t min_count) const;

    /**
     * @brief Returns t_start adjusted to an earlier timestamp if the window [t_start, t_end] contains fewer
     *        than kMinTxnsPerCategoryInStabilityWindow 1st-attempt transactions for any category.
     */
    double GetAdjustedTStartForMinTxnCount(double t_start, double t_end) const;

    /**
     * @brief Constructs SimulationResult object and records transaction stats across steady-state window [t_start, t_end].
     */
    SimulationResult ComputeResult(double t_start, double t_end, bool is_saturated, bool is_converged) const;

public:
    Simulator();
    explicit Simulator(Workload workload);

    /**
     * @brief Computes the lowest active HLC commit timestamp (`txn->commit_timestamp`) among all ACTIVE transactions.
     *        Used as the watermark boundary for safe MVCC history garbage collection.
     */
    double GetLowestActiveTxnTimestamp() const;

    // Determines read refresh latency based on transaction read locality (local vs remote)
    double GetReadRefreshLatency(const TxnPtr& txn) const;

    // Run simulation with stopping criteria and return SimulationResult
    SimulationResult Run(double max_time_cutoff_ms = -1.0);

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
    const std::vector<TxnPtr>& GetTransactions() const { return transactions_; }
    const Workload& GetWorkload() const { return workload_; }
    ConcurrencyController& GetConcurrencyController() { return cc_; }
};

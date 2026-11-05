#pragma once

#include <queue>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cstdint>
#include <random>
#include "ConcurrencyController.h"
#include "Transaction.h"
#include "Workload.h"
#include "SimulationResult.h"
#include "simulations/core/convergence/ConvergenceDriver.h"
#include "simulations/core/lock/WaitingQueueStats.h"

/**
 * @brief Discrete simulation event types for CockroachDB transaction processing lifecycle.
 */
enum class EventType {
    TXN_DISPATCH,                ///< New transaction dispatch / arrival event.
    REQUEST_READ,                ///< Transaction issuing MVCC read requests.
    REQUEST_READ_REFRESH_READ,   ///< Transaction attempting read refresh after encountering a pushed timestamp on read.
    REQUEST_WRITE_INTENT,        ///< Transaction attempting to acquire/store write intents on target key regions.
    REQUEST_READ_REFRESH_WRITE,  ///< Transaction attempting read refresh after encountering write intent conflicts.
    REQUEST_COMMIT,              ///< Transaction entering commit phase / STAGING state.
    ASYNC_COMMIT_RESOLVE,        ///< Coordinator asynchronously resolving write locks (intents).
    TXN_ABORT,                   ///< Aborting transaction and cleaning up write intents / dependency graph.
    RO_TXN_DISPATCH              ///< TXN_DISPATCH on the separate RO stream (sim_core::TxnStreams).
};

/**
 * @brief Discrete simulation event stored in the simulator priority queue.
 */
struct Event {
    double timestamp_ms{0.0};    ///< Scheduled simulation time in milliseconds when event triggers.
    uint64_t random_priority{0}; ///< Uniform random tie-breaker for events scheduled at the exact same timestamp.
    uint64_t event_id{0};        ///< Monotonically increasing unique tie-breaker ID for deterministic event order.
    EventType type{EventType::TXN_DISPATCH}; ///< Event type discriminator.
    TxnPtr txn{nullptr};         ///< Pointer to target transaction instance associated with this event.
    Key key;                     ///< Target database Key for key-specific write intent requests.
    double target_timestamp{0.0};///< Target pushed timestamp for read refresh validation events.
    uint32_t region_id{0};       ///< Target database region ID for legacy/compatibility if needed.
    uint32_t read_refresh_for_write_count{0}; ///< Generation tag to invalidate obsolete write events in O(1).

    bool operator>(const Event& other) const {
        if (timestamp_ms != other.timestamp_ms) {
            return timestamp_ms > other.timestamp_ms;
        }
        if (random_priority != other.random_priority) {
            return random_priority > other.random_priority;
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
class Simulator : public sim_core::ConvergenceDriver<Simulator> {
private:
    Workload workload_;           ///< Workload configuration containing database topology, categories, and rates.
    ConcurrencyController cc_;   ///< Concurrency controller enforcing CockroachDB serializable MVCC and SSI locking.

    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> event_queue_;
    uint64_t next_event_id_{1};
    double current_time_ms_{0.0};
    /// Both event generators follow the workload seed. The offsets map the default seed onto
    /// the streams these generators always had, so default runs are unchanged.
    std::mt19937 rng_;
    /// Draws the jitter and tie-breakers of the separate RO stream's events, so that the RW
    /// events' draws match an RO-free run.
    std::mt19937 ro_event_rng_;

    std::vector<TxnPtr> transactions_;
    /// Each txn's position in transactions_, which RO-stream ids do not index directly.
    std::unordered_map<TxnId, size_t> slot_of_txn_;

    double last_mvcc_gc_watermark_ts_{0.0};

    static constexpr double kDefaultMaxSimulationTimeCutoffMs{100000.0};
    double stability_interval_ms{5000.0};
    double check_abort_rate_saturation_ms{5000.0};
    double check_interim_time_ms{1000.0};
    double max_simulation_time_cutoff_ms{kDefaultMaxSimulationTimeCutoffMs};
    size_t total_aborts_count_{0};

    bool sample_waiting_queues_{false};
    double next_waiting_queue_sample_ms_{0.0};
    sim_core::WaitingQueueStats waiting_queue_stats_;
    /// Every key the database declares, so a sample can report the uncontended ones too. Computed
    /// once: the concurrency controller's tables are sparse and know only the keys it has touched.
    size_t total_keys_{0};

    void SampleWaitingQueuesIfDue(double now_ms);

    void ScheduleEvent(double timestamp_ms, EventType type, const TxnPtr& txn, double target_timestamp = 0.0, const Key& key = Key(), uint32_t read_refresh_for_write_count = 0);
    void HandleStatusChange(const TxnStatusChange& change, double event_time_ms);
    void CheckAndRunMVCCGarbageCollection();
    void AbortTransaction(const TxnPtr& txn, double event_time_ms);







    double GetLowestActiveTxnTimestamp() const;

    // Determines read refresh latency based on transaction read/write locality (local vs remote)
    double GetReadRefreshLatency(const TxnPtr& txn, bool is_for_write) const;

    // Step simulation: process the single next event in the queue. Returns false if queue is empty.
    bool Step();

    SimulationResult ComputeResult(double t_start, double t_end, bool is_saturated, bool is_converged,
                                   bool throughput_unfulfilled = false) const;

public:
    explicit Simulator(Workload workload);

    // Accessors used by sim_core::ConvergenceDriver.
    double ConvCurrentTime() const { return current_time_ms_; }
    const std::vector<TxnPtr>& ConvTransactions() const { return transactions_; }
    static double ConvRefStart(const TxnPtr& txn) { return txn->original_start_timestamp; }
    static bool ConvIsAborted(const TxnPtr& txn) { return txn->GetStatus() == TxnStatus::ABORTED; }
    size_t ConvNumCategories() const { return workload_.categories.size(); }
    double ConvCategoryWeight(size_t i) const { return workload_.categories[i].second; }
    double ConvTargetTxnPerSecond() const { return workload_.kTxnPerSecond; }

    /// Bounds a run that would otherwise go to the default cutoff. The 2PL simulator exposes the
    /// same knob as a public member; this is the equivalent, used to keep contended tests quick.
    void SetMaxSimulationTimeCutoffMs(double cutoff_ms) { max_simulation_time_cutoff_ms = cutoff_ms; }

    /// Starts recording per-key wait depth every kWaitingQueueCheckIntervalMs. Call before Run().
    void EnableWaitingQueueSampling() { sample_waiting_queues_ = true; }

    const sim_core::WaitingQueueStats& GetWaitingQueueStats() const { return waiting_queue_stats_; }

    // Run simulation with stopping criteria and return SimulationResult
    SimulationResult Run();
};

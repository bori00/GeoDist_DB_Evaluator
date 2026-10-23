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
#include "simulations/core/convergence/ConvergenceDriver.h"
#include "simulations/core/utils/WallClockBudget.h"
#include "Transaction.h"
#include "Workload.h"

/**
 * @brief Discrete simulation event types representing transaction phase transitions.
 */
enum class EventType {
    TxnArrival,            ///< The RW stream (every category, without a separate RO stream).
    NoLocksPhase1Done,
    ReadPhaseDone,
    WritePhaseDone,
    // RO txns (PR_spanner_RO.md); none of these is scheduled unless the workload has RO categories.
    RoTxnArrival,          ///< The separate RO stream, if the workload has one.
    RoDbArrival,           ///< Reaches the DB: takes s_read, requests every key in its home region.
    RoReadRemote,          ///< The request reaches the remote leaders.
    RoKeyReadLocally,      ///< A follower has caught up and serves `key`.
    RoRemoteAnswer,        ///< A remote leader's answer for `key` reaches the txn.
    RoDone,                ///< Done computing.
    MinNextTsTick          ///< Every kMinNextTsTickMs while RO tracking is on: advances min_next_ts.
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
    /// RO key events only.
    Key key{};
};

/**
 * @brief Comparator for Event min-heap priority queue (earliest timestamp first).
 */
struct EventPriorityCompare {
    bool operator()(const Event& a, const Event& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

/// How often min_next_ts advances while RO tracking is on.
constexpr double kMinNextTsTickMs = 1.0;

/// Maximum simulation wall-clock time limit (in ms) before forcing an early exit (1000s).
constexpr double kMaxSimulationTimeCutoffMs = 1000000.0;

/// Minimum number of transactions per category required in the stability window.

/// Minimum number of transactions per category required for abort rate saturation.

/**
 * @brief Discrete Event Simulator for Two-Phase Locking (2PL) concurrency control.
 *
 * Simulates transaction arrivals, locking request phases, lock contention, aborts/retries,
 * and computes overall performance, latency distributions, and stability metrics.
 */
class Simulator : public sim_core::ConvergenceDriver<Simulator> {
public:
    const Workload& workload;
    LockingSystem locking_system;

    double stability_interval_ms{5000.0};
    double check_interim_time_ms{1000.0};
    double check_abort_rate_saturation_ms{1000.0};
    double max_simulation_time_cutoff_ms{kMaxSimulationTimeCutoffMs};

    Simulator(const Workload& wl)
        : sim_core::ConvergenceDriver<Simulator>(sim_core::convergence_presets::FamilyA()),
          workload(wl), locking_system(wl.db, wl.allow_wound_after_prepare) {
        if (workload.kTxnPerSecond > 0.0) {
            stability_interval_ms = std::max((100.0 / workload.kTxnPerSecond) * 1000.0, 5000.0);
        }
        check_interim_time_ms = stability_interval_ms / 5.0;
        check_abort_rate_saturation_ms = stability_interval_ms / 5.0;

        double min_weight = 1.0;
        for (const auto& cat_pair : workload.categories) {
            if (cat_pair.second > 0.0 && cat_pair.second < min_weight) {
                min_weight = cat_pair.second;
            }
        }
        if (workload.kTxnPerSecond > 0.0 && min_weight > 0.0) {
            double req_cutoff = (convergence_config().min_txns_stability * 3.0) / (min_weight * workload.kTxnPerSecond) * 1000.0;
            max_simulation_time_cutoff_ms = std::max(kMaxSimulationTimeCutoffMs, req_cutoff);
        }
        if (workload.HasROCategories()) {
            locking_system.EnableRoTracking(workload.clock);
        }
    }

    double GetCurrentTime() const { return current_time_; }

    /// Starts recording lock-queue depth every kWaitingQueueCheckIntervalMs. Call before Run().
    void EnableWaitingQueueSampling() { sample_waiting_queues_ = true; }

    const sim_core::WaitingQueueStats& GetWaitingQueueStats() const { return waiting_queue_stats_; }

    // Accessors used by sim_core::ConvergenceDriver.
    double ConvCurrentTime() const { return current_time_; }
    const std::vector<std::shared_ptr<Transaction>>& ConvTransactions() const { return transactions_; }
    static double ConvRefStart(const std::shared_ptr<Transaction>& txn) { return txn->start_timestamp; }
    static bool ConvIsAborted(const std::shared_ptr<Transaction>& txn) { return txn->is_aborted; }
    size_t ConvNumCategories() const { return workload.categories.size(); }
    double ConvCategoryWeight(size_t i) const { return workload.categories[i].second; }
    double ConvTargetTxnPerSecond() const { return workload.kTxnPerSecond; }

    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const { return transactions_; }







    /**
     * @brief Executes the discrete event simulation.
     */
    SimulationResult Run() {
        double next_check_time_ms = check_interim_time_ms;
        bool is_saturated = false;
        bool is_converged = false;
        bool throughput_unfulfilled = false;
        double t_start = 0.0;
        double t_end = 0.0;
        bool stopped = false;
        sim_core::WallClockBudget wall_clock;
        bool wall_clock_stopped = false;

        if (events_.empty() && ro_events_.empty() && current_time_ == 0.0) {
            events_.push(Event{current_time_, EventType::TxnArrival, nullptr});
            if (workload.streams().HasSeparateRoStream()) {
                ro_events_.push(Event{current_time_, EventType::RoTxnArrival, nullptr});
            }
            if (locking_system.RoTrackingEnabled()) {
                ro_events_.push(Event{current_time_, EventType::MinNextTsTick, nullptr});
            }
        }

        while (!events_.empty() || !ro_events_.empty()) {
            wall_clock_stopped = wall_clock.Exceeded();
            if (current_time_ >= max_simulation_time_cutoff_ms || wall_clock_stopped) {
                double t_comp = GetTCompletedUpTo();
                t_end = t_comp;
                t_start = std::max(0.0, t_comp - stability_interval_ms);
                t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
                stopped = true;
                is_saturated = false;
                is_converged = false;
                break;
            }

            Event event = PopNextEvent();

            current_time_ = event.timestamp;
            // First in every event: RO tracking stamps prepares and applies with this time.
            locking_system.AdvanceTime(current_time_);

            // Before the event is applied, so the sample describes the state the queues were
            // actually in at this instant rather than the state after whatever lands on it.
            SampleWaitingQueuesIfDue(current_time_);

            if (current_time_ >= next_check_time_ms) {
                // 1. Abort Rate Saturation Check (over last check_abort_rate_saturation_ms before t_resolved)
                double t_res = GetTResolvedUpTo();
                if (t_res >= check_abort_rate_saturation_ms) {
                    double sat_start = t_res - check_abort_rate_saturation_ms;
                    if (CheckAbortRateSaturation(sat_start, t_res)) {
                        is_saturated = true;
                        is_converged = false;
                        t_start = 0.0;
                        t_end = current_time_;
                        stopped = true;
                        std::cout << "[SATURATION] Abort rate > 0.99 over last " << check_abort_rate_saturation_ms 
                                  << "ms (up to t_resolved = " << t_res << "ms) at simulation time " 
                                  << current_time_ << "ms. Stopping simulation.\n";
                        break;
                    }
                }

                // 2. Stability Check (over last stability_interval_ms before t_completed)
                double t_comp = GetTCompletedUpTo();
                if (t_comp >= stability_interval_ms) {
                    double stab_start = std::max(0.0, t_comp - stability_interval_ms);
                    stab_start = GetAdjustedTStartForMinTxnCount(stab_start, t_comp);
                    bool has_enough_txns = HasEnoughTxnsPerCategory(stab_start, t_comp, convergence_config().min_txns_stability);
                    bool increasing = CheckStabilityTrends(stab_start, t_comp);
                    // 3. Throughput Check, over the window ending at the present instant rather
                    // than at t_completed -- the only one of the three that sees the backlog.
                    bool throughput_met = CheckThroughputMet(stability_interval_ms);

                    // Short of the requested rate and no longer climbing: the rate will not be
                    // reached, so stop rather than run to the cutoff.
                    if (!throughput_met && CheckThroughputUnfulfilled(stability_interval_ms)) {
                        is_saturated = false;
                        is_converged = false;
                        throughput_unfulfilled = true;
                        t_end = t_comp;
                        t_start = stab_start;
                        stopped = true;
                        std::cout << "[THROUGHPUT] Delivered throughput settled below the requested rate at "
                                  << current_time_ << "ms. Stopping simulation.\n";
                        break;
                    }

                    if (!has_enough_txns || increasing || !throughput_met) {
                        next_check_time_ms += check_interim_time_ms;
                    } else {
                        // Reached stability
                        is_saturated = false;
                        is_converged = true;
                        t_end = t_comp;
                        t_start = stab_start;
                        stopped = true;
                        std::cout << "[STABLE] Simulation reached stability at " << current_time_ 
                                  << "ms. Window: [" << t_start << ", " << t_end << "]ms.\n";
                        break;
                    }
                } else {
                    next_check_time_ms += check_interim_time_ms;
                }
            }

            if (event.txn && event.txn->is_aborted) {
                continue;
            }

            switch (event.type) {
                case EventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    // Schedule next transaction arrival based on TxnPerSecond
                    double inter_arrival_ms = 1000.0 / workload.streams().RwTxnPerSecond();
                    events_.push(Event{current_time_ + inter_arrival_ms, EventType::TxnArrival, nullptr});

                    double remote_delay = (txn->is_sent_remotely ? 0.5 * workload.kWRTTMs : 0.0);
                    if (locking_system.RoTrackingEnabled() && txn->IsRO()) {
                        // RO: takes no locks and skips the phases; it only reads, at s_read.
                        ro_events_.push(Event{current_time_ + remote_delay, EventType::RoDbArrival, txn});
                    } else {
                        // RW: first phase, NoLocks Phase 1.
                        events_.push(Event{
                            current_time_ + txn->category.no_locks_1_latency_ms + remote_delay,
                            EventType::NoLocksPhase1Done,
                            txn
                        });
                    }
                    break;
                }

                case EventType::RoTxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextRoTxn(current_time_));
                    transactions_.push_back(txn);
                    ro_events_.push(Event{current_time_ + 1000.0 / workload.streams().RoTxnPerSecond(),
                                          EventType::RoTxnArrival, nullptr});
                    double remote_delay = (txn->is_sent_remotely ? 0.5 * workload.kWRTTMs : 0.0);
                    ro_events_.push(Event{current_time_ + remote_delay, EventType::RoDbArrival, txn});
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
                        // The commit wait is served before the locks are released, so it is added
                        // here rather than at WritePhaseDone -- it extends the lock-holding window
                        // and therefore stalls conflicting transactions too.
                        events_.push(Event{
                            current_time_ + txn->category.read_write_locks_latency_ms
                                          + txn->commit_wait_penalty_ms,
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

                case EventType::RoDbArrival: {
                    auto txn = event.txn;
                    txn->s_read = workload.clock->At(txn->home_region_id, current_time_).Latest();
                    txn->StartRoReads();
                    ProcessGrantResult(locking_system.RequestRoReadLocal(txn));
                    FinishRoTxnIfReady(txn);
                    ro_events_.push(Event{current_time_ + FollowerReplicaDelayMs(), EventType::RoReadRemote, txn});
                    break;
                }

                case EventType::RoReadRemote: {
                    if (event.txn->ro_completed) break;
                    ProcessGrantResult(locking_system.RequestRoReadRemote(event.txn));
                    break;
                }

                case EventType::RoKeyReadLocally: {
                    if (event.txn->ro_completed) break;
                    event.txn->MarkRoKeyReadLocally(event.key);
                    FinishRoTxnIfReady(event.txn);
                    break;
                }

                case EventType::RoRemoteAnswer: {
                    if (event.txn->ro_completed) break;
                    event.txn->MarkRoKeyArrivedFromRemoteLeader(event.key);
                    FinishRoTxnIfReady(event.txn);
                    break;
                }

                case EventType::RoDone: {
                    event.txn->end_timestamp = current_time_;
                    break;
                }

                case EventType::MinNextTsTick: {
                    ProcessGrantResult(locking_system.AdvanceMinNextTs());
                    ro_events_.push(Event{current_time_ + kMinNextTsTickMs, EventType::MinNextTsTick, nullptr});
                    break;
                }
            }
        }

        if (!stopped) {
            double t_comp = GetTCompletedUpTo();
            t_end = t_comp;
            t_start = std::max(0.0, t_comp - stability_interval_ms);
            t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
            is_saturated = false;
            is_converged = false;
        }

        SimulationResult result = ComputeResult(t_start, t_end, is_saturated, is_converged, throughput_unfulfilled);
        if (wall_clock_stopped) result.MarkSimulationStopped();
        return result;
    }

private:
    double current_time_{0.0};
    std::vector<std::shared_ptr<Transaction>> transactions_;
    /// RW events. RO events and ticks live in ro_events_, so they cannot change the order in which
    /// equal-timestamp RW events pop: the RW timeline is then exactly that of an RO-free run.
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> ro_events_;

    /// The earliest event of either queue; RW first on a tie.
    Event PopNextEvent() {
        auto& queue = (ro_events_.empty() ||
                       (!events_.empty() && events_.top().timestamp <= ro_events_.top().timestamp))
                          ? events_ : ro_events_;
        Event event = queue.top();
        queue.pop();
        return event;
    }

    /// Total transaction aborts over the whole run, matching Cockroach's counter.
    /// 2PL uses wound-wait, which *prevents* deadlocks rather than detecting
    /// them, so its deadlock-abort count is always 0.
    size_t total_aborts_count_{0};

    void ProcessGrantResult(const LockGrantResult& result) {
        std::set<std::shared_ptr<Transaction>> processed_aborts;
        for (const auto& ab : result.aborted_txns) {
            if (!ab || processed_aborts.count(ab) > 0) continue;
            processed_aborts.insert(ab);

            total_aborts_count_++;
            ab->is_aborted = true;
            if (workload.restart_aborted_txns) {
                auto new_txn = std::make_shared<Transaction>(
                    ab->txn_id,
                    ab->category,
                    ab->read_keys,
                    ab->write_keys,
                    ab->start_timestamp,
                    ab->category_index,
                    ab->is_sent_remotely,
                    // Same client, same gateway: a retry is stamped by the region that stamped the
                    // aborted attempt, not a freshly drawn one.
                    ab->home_region_id,
                    // The retry commits later, under whatever epsilon holds then, so this is a
                    // fresh draw rather than the aborted attempt's penalty.
                    workload.SampleCommitWaitPenaltyMs(ab->category, ab->home_region_id, current_time_)
                );
                new_txn->attempt_count = ab->attempt_count + 1;

                auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                if (it != transactions_.end()) {
                    *it = new_txn;
                } else {
                    transactions_.push_back(new_txn);
                }

                double remote_delay = (new_txn->is_sent_remotely ? 1.0 * workload.kWRTTMs : 0.0);
                events_.push(Event{
                    current_time_ + new_txn->category.no_locks_1_latency_ms + remote_delay,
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
                // Commit wait is held before releasing the locks; see the note at the other
                // WritePhaseDone scheduling site.
                events_.push(Event{
                    current_time_ + w_txn->category.read_write_locks_latency_ms
                                  + w_txn->commit_wait_penalty_ms,
                    EventType::WritePhaseDone,
                    w_txn
                });
            }
        }
        for (const auto& read : result.ro_key_reads) {
            if (read.txn->ro_completed) continue;
            switch (read.path) {
                case RoReadPath::LocalLeader:
                    read.txn->MarkRoKeyReadLocally(read.key);
                    FinishRoTxnIfReady(read.txn);
                    break;
                case RoReadPath::FollowerAtLeader: {
                    // The follower serves once it has caught up with the leader at leader_time.
                    const double available_ms = std::max(current_time_, read.leader_time_ms + FollowerReplicaDelayMs());
                    if (available_ms <= current_time_) {
                        read.txn->MarkRoKeyReadLocally(read.key);
                        FinishRoTxnIfReady(read.txn);
                    } else {
                        ro_events_.push(Event{available_ms, EventType::RoKeyReadLocally, read.txn, read.key});
                    }
                    break;
                }
                case RoReadPath::RemoteLeader:
                    ro_events_.push(Event{current_time_ + FollowerReplicaDelayMs(), EventType::RoRemoteAnswer,
                                          read.txn, read.key});
                    break;
            }
        }
    }

    /// How far a replica lags its leader, and how long a remote leader's answer travels.
    double FollowerReplicaDelayMs() const { return 0.5 * workload.kWRTTMs; }

    /// The first path to have every key wins: the txn computes, then is done. Completing it here
    /// stops the LockingSystem from tracking its other reads.
    ///
    /// The disk read is added here, once: every key is read in parallel at its serving replica,
    /// so it delays each key by the same amount.
    void FinishRoTxnIfReady(const std::shared_ptr<Transaction>& txn) {
        if (txn->ro_completed || !(txn->IsRoLocalReady() || txn->IsRoRemoteReady())) return;
        txn->ro_completed = true;
        ro_events_.push(Event{current_time_ + workload.read_time_ms + workload.compute_time_ms,
                              EventType::RoDone, txn});
    }

    /**
     * @brief Records the lock queues at @p now_ms, if an interval has passed since the last sample.
     *
     * The only state the locking system can report is its state right now, so a sample is stamped
     * with the actual time it was taken and no others are invented for the marks a quiet stretch
     * skipped over. That makes the series irregular -- one sample in each 100 ms bucket that
     * contains an event, none in the buckets that do not -- which is what the run can honestly say.
     *
     * The next mark is snapped past @p now_ms rather than advanced by one interval, so a long gap
     * cannot leave the schedule trailing behind the clock.
     */
    void SampleWaitingQueuesIfDue(double now_ms) {
        if (!sample_waiting_queues_) return;
        if (now_ms < next_waiting_queue_sample_ms_) return;
        waiting_queue_stats_.AddSample(now_ms, locking_system.GetWaitingQueueDepthHistogram());
        next_waiting_queue_sample_ms_ =
            std::floor(now_ms / sim_core::kWaitingQueueCheckIntervalMs) *
                sim_core::kWaitingQueueCheckIntervalMs +
            sim_core::kWaitingQueueCheckIntervalMs;
    }

    bool sample_waiting_queues_{false};
    double next_waiting_queue_sample_ms_{0.0};
    sim_core::WaitingQueueStats waiting_queue_stats_;

    SimulationResult ComputeResult(double t_start, double t_end, bool is_saturated, bool is_converged,
                                   bool throughput_unfulfilled = false) const {
        double t_completed = GetTCompletedUpTo();
        double t_resolved = GetTResolvedUpTo();
        SimulationResult result(current_time_,
                                 transactions_.size(),
                                 workload.restart_aborted_txns,
                                 t_start,
                                 t_end,
                                 workload.kTxnPerSecond,
                                 workload.categories,
                                 is_saturated,
                                 is_converged,
                                 throughput_unfulfilled,
                                 t_completed,
                                 t_resolved,
                                 total_aborts_count_,
                                 /*deadlock_aborts_count=*/0,
                                 workload.category_file_indices);

        for (const auto& txn : transactions_) {
            result.Record(txn, txn->start_timestamp);
            result.RecordRoReadPaths(*txn, txn->start_timestamp);
        }

        result.FinalizeAnalysis();
        result.SetWaitingQueueStats(waiting_queue_stats_);

        return result;
    }
};

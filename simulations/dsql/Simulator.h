#pragma once

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "AdjudicatorSystem.h"
#include "SimulationResult.h"
#include "Transaction.h"
#include "Workload.h"
#include "simulations/core/convergence/ConvergenceDriver.h"
#include "simulations/core/utils/WallClockBudget.h"

// Discrete-event simulator for DSQL: optimistic concurrency control, decided at commit time by the
// adjudicators, one per region (PR_dsql_clocks.md, PR_dsql_per_region.md). An attempt reads at
// T_read, stalling until storage is complete up to it, and executes for
// pre_commit_decide_latency_ms. The remote regions' adjudicators validate their keys 0.5 WRTT
// before the end of that phase, the home one at its end, where it also counts the votes and
// decides; the remote regions learn the decision 0.5 WRTT later. A committed writer ends
// post_commit_latency_ms after the decision, plus its QP's commit wait. An aborted attempt is
// retried post_abort_latency_ms later from the same home region, or fails for good if the
// workload does not restart aborted transactions.
//
// A transaction-list simulator, like 2PL and Cockroach: latency is measured end to end, retries
// included, from the first attempt's start, and runs stop on sim_core::ConvergenceDriver's
// criteria.

enum class EventType {
    TxnArrival,           ///< A new transaction arrives and starts its first attempt.
    RoTxnArrival,         ///< The same, on the separate RO stream (sim_core::TxnStreams).
    AttemptStart,         ///< A retry starts.
    RemoteValidation,     ///< The commit request reaches the remote regions' adjudicators.
    PreCommitDecideDone,  ///< An attempt reaches the home adjudicator's decision.
    RemoteCommitArrival,  ///< The commit reaches the remote regions' adjudicators.
    RemoteAbortArrival,   ///< The abort reaches the remote regions' adjudicators.
};

// Equal timestamps are common (whole-millisecond latencies, a fixed arrival grid), and their order
// decides which of two simultaneous commits on a key wins. std::priority_queue leaves that order
// unspecified and dependent on its push history, so the sequence number fixes it.
struct Event {
    double timestamp{0.0};
    uint64_t sequence{0};  ///< First scheduled, first processed among equal timestamps.
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn;

    bool operator>(const Event& other) const {
        if (timestamp != other.timestamp) return timestamp > other.timestamp;
        return sequence > other.sequence;
    }
};

constexpr double kMaxSimulationTimeCutoffMs = 100000.0;

/// A read-only txn's execution: in-region read (6 ms) + compute (6 ms), single- or multi-region
/// alike, as in the analytical model. Its category's pre_commit_decide_latency_ms is not used: for
/// a multi-region category that phase also covers the adjudicator round trip, which RO skips.
constexpr double kReadOnlyExecutionMs = 12.0;

class Simulator : public sim_core::ConvergenceDriver<Simulator> {
public:
    using TxnPtr = std::shared_ptr<Transaction>;

    explicit Simulator(Workload wl)
        : sim_core::ConvergenceDriver<Simulator>(sim_core::convergence_presets::FamilyA()),
          workload_(std::move(wl)),
          adjudicator_(workload_) {
        // Timed as for 2PL: every window spans enough transactions even at low request rates.
        if (workload_.kTxnPerSecond > 0.0) {
            stability_interval_ms_ = std::max((100.0 / workload_.kTxnPerSecond) * 1000.0, 5000.0);
        }
        check_interim_time_ms_ = stability_interval_ms_ / 5.0;
        check_abort_rate_saturation_ms_ = stability_interval_ms_ / 5.0;

        double min_weight = 1.0;
        for (const auto& cat_pair : workload_.categories) {
            if (cat_pair.second > 0.0 && cat_pair.second < min_weight) {
                min_weight = cat_pair.second;
            }
        }
        if (workload_.kTxnPerSecond > 0.0 && min_weight > 0.0) {
            double req_cutoff = (convergence_config().min_txns_stability * 3.0) /
                                (min_weight * workload_.kTxnPerSecond) * 1000.0;
            max_simulation_time_cutoff_ms_ = std::max(kMaxSimulationTimeCutoffMs, req_cutoff);
        }
    }

    /// OCC holds no locks, so there are no waiting queues to sample.
    void EnableWaitingQueueSampling() {}

    /// Bounds a run that would otherwise go to the default cutoff, e.g. to keep tests quick.
    void SetMaxSimulationTimeCutoffMs(double cutoff_ms) { max_simulation_time_cutoff_ms_ = cutoff_ms; }

    double GetCurrentTime() const { return current_time_; }
    const std::vector<TxnPtr>& GetTransactions() const { return transactions_; }

    // Accessors used by sim_core::ConvergenceDriver. Latency runs from the first attempt's start.
    double ConvCurrentTime() const { return current_time_; }
    const std::vector<TxnPtr>& ConvTransactions() const { return transactions_; }
    static double ConvRefStart(const TxnPtr& txn) { return txn->original_start_time_ms; }
    static bool ConvIsAborted(const TxnPtr& txn) { return txn->is_aborted; }
    size_t ConvNumCategories() const { return workload_.categories.size(); }
    double ConvCategoryWeight(size_t i) const { return workload_.categories[i].second; }
    double ConvTargetTxnPerSecond() const { return workload_.kTxnPerSecond; }

    SimulationResult Run() {
        double next_check_time_ms = check_interim_time_ms_;
        bool is_saturated = false;
        bool is_converged = false;
        bool throughput_unfulfilled = false;
        double t_start = 0.0;
        double t_end = 0.0;
        bool stopped = false;
        sim_core::WallClockBudget wall_clock;
        bool wall_clock_stopped = false;

        if (events_.empty() && current_time_ == 0.0 && workload_.kTxnPerSecond > 0.0) {
            Schedule(0.0, EventType::TxnArrival, nullptr);
            if (workload_.streams().HasSeparateRoStream()) {
                Schedule(0.0, EventType::RoTxnArrival, nullptr);
            }
        }

        while (!events_.empty()) {
            wall_clock_stopped = wall_clock.Exceeded();
            if (current_time_ >= max_simulation_time_cutoff_ms_ || wall_clock_stopped) {
                double t_comp = GetTCompletedUpTo();
                t_end = t_comp;
                t_start = GetAdjustedTStartForMinTxnCount(
                    std::max(0.0, t_comp - stability_interval_ms_), t_end);
                stopped = true;
                break;
            }

            Event event = events_.top();
            events_.pop();
            current_time_ = event.timestamp;

            if (current_time_ >= next_check_time_ms) {
                // 1. Abort-rate saturation, over the last window before t_resolved.
                double t_res = GetTResolvedUpTo();
                if (t_res >= check_abort_rate_saturation_ms_ &&
                    CheckAbortRateSaturation(t_res - check_abort_rate_saturation_ms_, t_res)) {
                    is_saturated = true;
                    t_start = 0.0;
                    t_end = current_time_;
                    stopped = true;
                    std::cout << "[SATURATION] Abort rate >= "
                              << convergence_config().saturation_abort_rate_threshold
                              << " over the last " << check_abort_rate_saturation_ms_
                              << "ms at simulation time " << current_time_
                              << "ms. Stopping simulation.\n";
                    break;
                }

                // 2. Stability, over the last window before t_completed.
                double t_comp = GetTCompletedUpTo();
                if (t_comp >= stability_interval_ms_) {
                    double stab_start = GetAdjustedTStartForMinTxnCount(
                        std::max(0.0, t_comp - stability_interval_ms_), t_comp);
                    bool has_enough_txns = HasEnoughTxnsPerCategory(
                        stab_start, t_comp, convergence_config().min_txns_stability);
                    bool increasing = CheckStabilityTrends(stab_start, t_comp);
                    // 3. Throughput, over the window ending now: the only check that sees a backlog.
                    bool throughput_met = CheckThroughputMet(stability_interval_ms_);

                    if (!throughput_met && CheckThroughputUnfulfilled(stability_interval_ms_)) {
                        throughput_unfulfilled = true;
                        t_end = t_comp;
                        t_start = stab_start;
                        stopped = true;
                        std::cout << "[THROUGHPUT] Delivered throughput settled below the "
                                     "requested rate at "
                                  << current_time_ << "ms. Stopping simulation.\n";
                        break;
                    }

                    if (has_enough_txns && !increasing && throughput_met) {
                        is_converged = true;
                        t_end = t_comp;
                        t_start = stab_start;
                        stopped = true;
                        std::cout << "[STABLE] Simulation reached stability at " << current_time_
                                  << "ms. Window: [" << t_start << ", " << t_end << "]ms.\n";
                        break;
                    }
                }
                next_check_time_ms += check_interim_time_ms_;
            }

            Process(event);
        }

        if (!stopped) {
            double t_comp = GetTCompletedUpTo();
            t_end = t_comp;
            t_start = GetAdjustedTStartForMinTxnCount(
                std::max(0.0, t_comp - stability_interval_ms_), t_end);
        }
        SimulationResult result = ComputeResult(t_start, t_end, is_saturated, is_converged, throughput_unfulfilled);
        if (wall_clock_stopped) result.MarkSimulationStopped();
        return result;
    }

private:
    void Schedule(double timestamp, EventType type, TxnPtr txn) {
        events_.push(Event{timestamp, next_sequence_++, type, std::move(txn)});
    }

    void Process(const Event& event) {
        switch (event.type) {
            case EventType::TxnArrival:
            case EventType::RoTxnArrival: {
                const bool ro_stream = event.type == EventType::RoTxnArrival;
                auto txn = std::make_shared<Transaction>(
                    ro_stream ? workload_.GetNextRoTxn(current_time_) : workload_.GetNextTxn(current_time_));
                slot_of_txn_[txn->txn_id] = transactions_.size();
                transactions_.push_back(txn);
                const auto& streams = workload_.streams();
                Schedule(current_time_ + 1000.0 / (ro_stream ? streams.RoTxnPerSecond()
                                                             : streams.RwTxnPerSecond()),
                         event.type, nullptr);
                StartAttempt(txn);
                break;
            }
            case EventType::AttemptStart:
                StartAttempt(event.txn);
                break;
            case EventType::RemoteValidation:
                adjudicator_.ValidateRemote(*event.txn, current_time_);
                break;
            case EventType::PreCommitDecideDone:
                Decide(event.txn);
                break;
            case EventType::RemoteCommitArrival:
                adjudicator_.NotifyRemote(*event.txn, /*committed=*/true);
                break;
            case EventType::RemoteAbortArrival:
                adjudicator_.NotifyRemote(*event.txn, /*committed=*/false);
                break;
        }
    }

    /// Reads stall until storage is complete up to T_read; the attempt then executes. A writer
    /// involving remote adjudicators reaches them 0.5 WRTT before its decision.
    void StartAttempt(const TxnPtr& txn) {
        double read_stall_ms =
            txn->read_keys.empty() ? 0.0 : adjudicator_.ReadStallMs(txn->t_read, current_time_);
        txn->read_stall_ms = read_stall_ms;
        const double execution_ms =
            txn->write_keys.empty() ? kReadOnlyExecutionMs : txn->category.pre_commit_decide_latency_ms;
        const double decide_ms = current_time_ + read_stall_ms + execution_ms;
        if (!txn->write_keys.empty() && adjudicator_.InvolvesRemoteRegions(*txn)) {
            if (execution_ms < RemoteTripMs()) {
                throw std::runtime_error(
                    "pre_commit_decide_latency_ms (" + std::to_string(execution_ms) +
                    ") does not cover the 0.5 WRTT trip to the remote adjudicators");
            }
            Schedule(decide_ms - RemoteTripMs(), EventType::RemoteValidation, txn);
        }
        Schedule(decide_ms, EventType::PreCommitDecideDone, txn);
    }

    /// One way between regions: how far the remote adjudicators run ahead of, and learn the
    /// decision behind, the home one.
    double RemoteTripMs() const { return 0.5 * workload_.kWRTTMs; }

    void Decide(const TxnPtr& txn) {
        // Read-only: done once it has read and computed. No validation, no commit wait.
        if (txn->write_keys.empty()) {
            txn->end_timestamp = current_time_;
            txn->is_aborted = false;
            return;
        }
        const bool remote = adjudicator_.InvolvesRemoteRegions(*txn);
        if (adjudicator_.Decide(*txn, current_time_)) {
            if (remote) Schedule(current_time_ + RemoteTripMs(), EventType::RemoteCommitArrival, txn);
            // The confirmation reaches the QP post_commit_latency_ms after the decision; a
            // writer's QP then waits for its commit timestamp to pass.
            double confirmation_ms = current_time_ + txn->category.post_commit_latency_ms;
            double commit_wait_ms =
                txn->t_commit ? adjudicator_.CommitWaitMs(*txn->t_commit, txn->home_region_id,
                                                          confirmation_ms)
                              : 0.0;
            txn->commit_wait_ms = commit_wait_ms;
            txn->end_timestamp = confirmation_ms + commit_wait_ms;
            txn->is_aborted = false;
            return;
        }

        total_aborts_count_++;
        // The remote adjudicators hold their claims until the abort reaches them.
        if (remote) Schedule(current_time_ + RemoteTripMs(), EventType::RemoteAbortArrival, txn);
        if (!workload_.restart_aborted_txns) {
            // Over for good, so no longer in flight: t_completed must be able to pass it.
            txn->is_aborted = true;
            txn->end_timestamp = current_time_;
            return;
        }
        // The retry replaces the aborted attempt in the transaction list at once, so the list
        // only ever holds a transaction's latest attempt.
        double retry_start_ms = current_time_ + txn->category.post_abort_latency_ms;
        auto retry = std::make_shared<Transaction>(workload_.CreateRetryTxn(*txn, retry_start_ms));
        transactions_[slot_of_txn_.at(txn->txn_id)] = retry;
        Schedule(retry_start_ms, EventType::AttemptStart, retry);
    }

    SimulationResult ComputeResult(double t_start, double t_end, bool is_saturated,
                                   bool is_converged, bool throughput_unfulfilled) const {
        SimulationResult result(current_time_, transactions_.size(),
                                workload_.restart_aborted_txns, t_start, t_end,
                                workload_.kTxnPerSecond, workload_.categories, is_saturated,
                                is_converged, throughput_unfulfilled, GetTCompletedUpTo(),
                                GetTResolvedUpTo(), total_aborts_count_,
                                /*deadlock_aborts_count=*/0);
        for (const auto& txn : transactions_) {
            result.Record(txn, txn->original_start_time_ms);
            result.RecordClockStalls(*txn, txn->original_start_time_ms);
        }
        result.FinalizeAnalysis();
        return result;
    }

    Workload workload_;
    AdjudicatorSystem adjudicator_;

    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> events_;
    uint64_t next_sequence_{0};
    double current_time_{0.0};

    /// One entry per transaction: its latest attempt.
    std::vector<TxnPtr> transactions_;
    std::unordered_map<TxnId, size_t> slot_of_txn_;
    size_t total_aborts_count_{0};

    double stability_interval_ms_{5000.0};
    double check_interim_time_ms_{1000.0};
    double check_abort_rate_saturation_ms_{1000.0};
    double max_simulation_time_cutoff_ms_{kMaxSimulationTimeCutoffMs};
};

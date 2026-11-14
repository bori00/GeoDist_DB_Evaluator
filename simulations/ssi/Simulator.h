#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include "SSIManager.h"
#include "SimulationResult.h"
#include "Workload.h"

#include "simulations/core/convergence/ConvergenceDriver.h"
#include "simulations/core/core/ActiveTxnsByTStart.h"
#include "simulations/core/core/TxnSummary.h"

#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/WallClockBudget.h"

// A transaction-list simulator, like 2PL, Cockroach and DSQL: latency is measured end to end,
// retries included, from the first attempt's start at the client, and runs stop on
// sim_core::ConvergenceDriver's criteria. The list holds a sim_core::TxnSummary per transaction,
// not the transaction itself.
//
// The database runs in one region; clients are spread uniformly over the workload's regions, and
// a remote client pays half a WRTT each way per client attempt. An aborted attempt is retried
// inside the database up to max_attempts_in_db times per client attempt, after which the
// rejection goes back to the client, which resubmits.
//
// A writer whose key is held by a PREPARED writer waits in that key's queue until the holder
// commits, and is then validated again.

enum class EventType {
    TxnArrival,
    ReadLocksPhase,
    WriteLocksPhase,
    CommitPhase,
    DurableCommitDone,
    TxnRetryArrival,
    AbortRateSaturationCheck,
    StabilityCheck,
    RoTxnArrival  ///< TxnArrival on the separate RO stream (sim_core::TxnStreams).
};

struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

struct EventPriorityCompare {
    bool operator()(const Event& a, const Event& b) const {
        return a.timestamp > b.timestamp;
    }
};



using SimulationStatus = sim_core::SimulationStatus;


static constexpr double kMaxSimulationTimeMs = 80000.0;

class Simulator : public sim_core::ConvergenceDriver<Simulator> {
public:
    using SummaryPtr = std::unique_ptr<sim_core::TxnSummary>;

    static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
    static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;
    static constexpr double kStabilityWindowMs = 5000.0;
    static constexpr double kStabilityCheckIntervalMs = 1000.0;

    const Workload& workload;
    SSIManager ssi_manager;
    const double max_simulation_time_ms;

    /// FamilyA with 100 stability-window transactions per category instead of 20. Clients are
    /// spread over the regions, so a category's latency is two spikes (local vs remote client)
    /// and its median over 20 samples flipped between them from seed to seed.
    static sim_core::ConvergenceConfig SsiConvergenceConfig() {
        sim_core::ConvergenceConfig cfg = sim_core::convergence_presets::FamilyA();
        cfg.min_txns_stability = 100;
        return cfg;
    }

    Simulator(const Workload& wl)
        : sim_core::ConvergenceDriver<Simulator>(SsiConvergenceConfig()),
          workload(wl), ssi_manager(wl.db),
          max_simulation_time_ms(MaxSimulationTimeMs(wl, kMaxSimulationTimeMs)) {}

    /// The run's time limit: at least @p floor_ms, room for 1000 requested transactions, and room
    /// for the rarest category to reach min_txns_stability three times over -- the same margin
    /// 2PL uses. Without the last term a rare category cannot converge before the run is cut off.
    double MaxSimulationTimeMs(const Workload& wl, double floor_ms) const {
        double tps = wl.kTxnPerSecond;
        if (tps <= 0.0) return floor_ms;
        double limit = std::max((1000.0 / tps) * 1000.0, floor_ms);
        double min_weight = 1.0;
        for (const auto& [category, weight] : wl.categories) {
            if (weight > 0.0 && weight < min_weight) min_weight = weight;
        }
        double rarest_ms = (convergence_config().min_txns_stability * 3.0) / (min_weight * tps) * 1000.0;
        return std::max(limit, rarest_ms);
    }

    /// Waiting-queue sampling is not implemented for SSI.
    void EnableWaitingQueueSampling() {}

    SimulationStatus GetStatus() const { return status_; }
    double GetCurrentTime() const { return current_time_; }

    // Accessors used by sim_core::ConvergenceDriver. Latency runs from the first attempt's start.
    double ConvCurrentTime() const { return current_time_; }
    const std::vector<SummaryPtr>& ConvTransactions() const { return transactions_; }
    static double ConvRefStart(const SummaryPtr& txn) { return txn->original_start_time_ms; }
    static bool ConvIsAborted(const SummaryPtr& txn) { return txn->is_aborted; }
    size_t ConvNumCategories() const { return workload.categories.size(); }
    double ConvCategoryWeight(size_t i) const { return workload.categories[i].second; }
    double ConvTargetTxnPerSecond() const { return workload.kTxnPerSecond; }

    SimulationResult Run() {
        current_time_ = 0.0;
        t_start_ = 0.0;
        t_end_ = 0.0;
        status_ = SimulationStatus::NOT_CONVERGED;
        transactions_.clear();
        slot_of_txn_.clear();
        total_aborts_count_ = 0;
        active_txns_.Clear();

        while (!events_.empty()) {
            events_.pop();
        }

        events_.push(Event{0.0, EventType::TxnArrival, nullptr});
        if (workload.streams().HasSeparateRoStream()) {
            events_.push(Event{0.0, EventType::RoTxnArrival, nullptr});
        }
        events_.push(Event{kAbortRateSaturationCheckIntervalMs, EventType::AbortRateSaturationCheck, nullptr});
        events_.push(Event{1000.0 + kStabilityWindowMs, EventType::StabilityCheck, nullptr});

        sim_core::WallClockBudget wall_clock;
        while (!events_.empty() && status_ == SimulationStatus::NOT_CONVERGED) {
            if (wall_clock.Exceeded()) {
                status_ = SimulationStatus::SIMULATION_STOPPED;
                break;
            }
            Event event = events_.top();
            events_.pop();

            if (event.timestamp > max_simulation_time_ms) {
                break;
            }

            current_time_ = event.timestamp;

            if (event.type != EventType::TxnArrival &&
                event.type != EventType::RoTxnArrival &&
                event.type != EventType::TxnRetryArrival &&
                event.type != EventType::AbortRateSaturationCheck &&
                event.type != EventType::StabilityCheck) {
                if (!event.txn || event.txn->status == TxnStatus::ABORTED) {
                    continue;
                }
            }

            switch (event.type) {
                case EventType::TxnArrival:
                case EventType::RoTxnArrival: {
                    const bool ro_stream = event.type == EventType::RoTxnArrival;
                    auto txn = std::make_shared<Transaction>(
                        ro_stream ? workload.GetNextRoTxn(current_time_) : workload.GetNextTxn(current_time_));
                    AddSummary(*txn);

                    const double tps = ro_stream ? workload.streams().RoTxnPerSecond()
                                                 : workload.streams().RwTxnPerSecond();
                    if (tps > 0.0) {
                        double inter_arrival_ms = 1000.0 / tps;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        events_.push(Event{next_arrival, event.type, nullptr});
                    }

                    // 0 for a write-only txn. The request first travels from the client.
                    double half_read_time = workload.ReadTimeMs(*txn) / 2.0;
                    events_.push(Event{current_time_ + workload.ClientOneWayMs(*txn) + half_read_time,
                                       EventType::ReadLocksPhase, txn});
                    break;
                }

                case EventType::ReadLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.readRequest(txn, current_time_);
                    active_txns_.Add(txn, txn->TStartMs());

                    if (txn->status == TxnStatus::ABORTED) {
                        ScheduleRetry(txn);
                    } else {
                        // Read part is 0 for a write-only txn.
                        double delay = (workload.ReadTimeMs(*txn) / 2.0) + workload.compute_time_ms;
                        events_.push(Event{current_time_ + delay, EventType::WriteLocksPhase, txn});
                    }
                    break;
                }

                case EventType::WriteLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.writeRequest(txn);

                    if (txn->status == TxnStatus::ABORTED) {
                        ScheduleRetry(txn);
                    } else {
                        events_.push(Event{current_time_ + 1.0, EventType::CommitPhase, txn});
                    }
                    break;
                }

                case EventType::CommitPhase: {
                    auto txn = event.txn;
                    // No disk write for a read-only txn.
                    auto aborted_txns = ssi_manager.commitRequest(
                        txn, current_time_ + workload.WriteTimeMs(*txn));

                    for (const auto& ab : aborted_txns) {
                        if (ab) {
                            ScheduleRetry(ab);
                        }
                    }

                    // A waiting txn stays ACTIVE in a key's queue until DurableCommitDone wakes it.
                    if (txn->status == TxnStatus::PREPARED) {
                        events_.push(Event{current_time_ + workload.WriteTimeMs(*txn), EventType::DurableCommitDone, txn});
                    }
                    break;
                }

                case EventType::DurableCommitDone: {
                    auto txn = event.txn;
                    if (txn->status == TxnStatus::PREPARED) {
                        txn->status = TxnStatus::COMMITTED;
                        txn->t_commit_ms = current_time_;
                        // The client sees the commit after its one-way trip back.
                        txn->end_timestamp = current_time_ + workload.ClientOneWayMs(*txn);
                        SummaryOf(*txn).end_timestamp = txn->end_timestamp;
                        txn->in_RW_conflicts.clear();
                        ssi_manager.releaseLocksOnCommit(txn);
                        for (const auto& waiter : ssi_manager.TakeWaitersOfCommittedWriter(txn)) {
                            events_.push(Event{current_time_, EventType::CommitPhase, waiter});
                        }
                    }
                    break;
                }

                case EventType::TxnRetryArrival: {
                    auto ab = event.txn;

                    auto new_txn = std::make_shared<Transaction>(
                        ab->txn_id,
                        ab->category,
                        ab->read_keys,
                        ab->write_keys,
                        current_time_,
                        ab->category_index,
                        ab->original_start_time_ms,
                        ab->client_region_id,
                        ab->attempt_count + 1
                    );
                    // The summary moves on to the retry, so it always describes the latest attempt.
                    SummaryOf(*new_txn).attempt_count = new_txn->attempt_count;

                    // 0 for a write-only txn.
                    double half_read_time = workload.ReadTimeMs(*new_txn) / 2.0;
                    events_.push(Event{current_time_ + half_read_time, EventType::ReadLocksPhase, new_txn});
                    break;
                }

                case EventType::AbortRateSaturationCheck: {
                    // Over the last window before t_resolved.
                    double t_res = GetTResolvedUpTo();
                    if (t_res >= kAbortRateSaturationIntervalMs &&
                        CheckAbortRateSaturation(t_res - kAbortRateSaturationIntervalMs, t_res)) {
                        status_ = SimulationStatus::ABORT_SATURATED;
                        t_start_ = 0.0;
                        t_end_ = current_time_;
                        break;
                    }
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(Event{next_check, EventType::AbortRateSaturationCheck, nullptr});
                    break;
                }

                case EventType::StabilityCheck: {
                    // Stability over the last window before t_completed; throughput over the
                    // window ending now, the only check that sees a backlog.
                    double t_comp = GetTCompletedUpTo();
                    if (t_comp >= 1000.0 + kStabilityWindowMs) {
                        double stab_start = GetAdjustedTStartForMinTxnCount(
                            std::max(0.0, t_comp - kStabilityWindowMs), t_comp);
                        bool has_enough_txns = HasEnoughTxnsPerCategory(
                            stab_start, t_comp, convergence_config().min_txns_stability);
                        bool increasing = CheckStabilityTrends(stab_start, t_comp);
                        bool throughput_met = CheckThroughputMet(kStabilityWindowMs);
                        if (!throughput_met && CheckThroughputUnfulfilled(kStabilityWindowMs)) {
                            status_ = SimulationStatus::THROUGHPUT_UNFULFILLED;
                            t_start_ = stab_start;
                            t_end_ = t_comp;
                            break;
                        }
                        if (has_enough_txns && !increasing && throughput_met) {
                            status_ = SimulationStatus::CONVERGED;
                            t_start_ = stab_start;
                            t_end_ = t_comp;
                            break;
                        }
                    }
                    double next_check = current_time_ + kStabilityCheckIntervalMs;
                    events_.push(Event{next_check, EventType::StabilityCheck, nullptr});
                    break;
                }
            }

            // A txn finishing may have been the last to overlap some committed readers.
            if (active_txns_.PopFinished() > 0) {
                ssi_manager.CleanupSireadLocks(std::min(active_txns_.EarliestTStartMs(), current_time_));
            }
        }

        if (status_ == SimulationStatus::NOT_CONVERGED || status_ == SimulationStatus::SIMULATION_STOPPED) {
            t_end_ = GetTCompletedUpTo();
            t_start_ = GetAdjustedTStartForMinTxnCount(std::max(0.0, t_end_ - kStabilityWindowMs), t_end_);
        }
        return ComputeResult();
    }

private:
    SimulationResult ComputeResult() const {
        SimulationResult result(current_time_, transactions_.size(),
                                workload.restart_aborted_txns, t_start_, t_end_,
                                workload.kTxnPerSecond, workload.categories,
                                status_ == SimulationStatus::ABORT_SATURATED,
                                status_ == SimulationStatus::CONVERGED,
                                status_ == SimulationStatus::THROUGHPUT_UNFULFILLED,
                                GetTCompletedUpTo(), GetTResolvedUpTo(), total_aborts_count_,
                                /*deadlock_aborts_count=*/0);
        if (status_ == SimulationStatus::SIMULATION_STOPPED) result.MarkSimulationStopped();
        for (const auto& summary : transactions_) {
            result.Record(summary, summary->original_start_time_ms);
        }
        result.FinalizeAnalysis();
        return result;
    }

    SimulationStatus status_{SimulationStatus::NOT_CONVERGED};
    double current_time_{0.0};
    /// The window the results are reported over.
    double t_start_{0.0};
    double t_end_{0.0};
    size_t total_aborts_count_{0};

    /// One entry per transaction, for the whole run: the outcome of its latest attempt. The
    /// Transaction object itself lives only while events or the SSI manager hold it.
    std::vector<SummaryPtr> transactions_;
    std::unordered_map<TxnId, size_t> slot_of_txn_;

    sim_core::TxnSummary& SummaryOf(const Transaction& txn) { return *transactions_[slot_of_txn_.at(txn.txn_id)]; }

    void AddSummary(const Transaction& txn) {
        slot_of_txn_[txn.txn_id] = transactions_.size();
        auto summary = std::make_unique<sim_core::TxnSummary>();
        summary->category_index = txn.category_index;
        summary->original_start_time_ms = txn.original_start_time_ms;
        transactions_.push_back(std::move(summary));
    }

    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;
    /// Every attempt that has taken its snapshot and not finished, by T_start (PR_Siread.md).
    sim_core::ActiveTxnsByTStart<Transaction> active_txns_;

    /// Records @p txn's abort and schedules its retry: in the database after 1 ms while it has
    /// in-DB attempts left, otherwise back at the client, which pays its round trip to resubmit.
    void ScheduleRetry(const std::shared_ptr<Transaction>& txn) {
        txn->in_RW_conflicts.clear();
        ssi_manager.releaseLocksOnAbort(txn);
        total_aborts_count_++;

        txn->status = TxnStatus::ABORTED;
        txn->is_aborted = true;

        if (!workload.restart_aborted_txns) {
            // Over for good, so no longer in flight: t_completed must be able to pass it.
            auto& summary = SummaryOf(*txn);
            summary.is_aborted = true;
            summary.end_timestamp = current_time_ + workload.ClientOneWayMs(*txn);
            return;
        }

        const uint32_t max_in_db = std::max<uint32_t>(workload.db.kMaxAttemptsInDBCount, 1);
        const bool in_db_attempts_left = (static_cast<uint32_t>(txn->attempt_count) % max_in_db) != 0;
        double retry_time = current_time_ + 1.0;
        if (!in_db_attempts_left) retry_time += 2.0 * workload.ClientOneWayMs(*txn);
        events_.push(Event{retry_time, EventType::TxnRetryArrival, txn});
    }
};

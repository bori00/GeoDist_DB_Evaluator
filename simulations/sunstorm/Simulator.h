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
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include "ConcurrencyController.h"
#include "Workload.h"
#include "SimulationResult.h"

#include "simulations/core/convergence/ConvergenceDriver.h"
#include "simulations/core/core/ActiveTxnsByTStart.h"
#include "simulations/core/core/TxnSummary.h"
#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/WallClockBudget.h"

// A transaction-list simulator, like 2PL, Cockroach and DSQL: latency is measured end to end,
// retries included, from the first attempt's start, and runs stop on sim_core::ConvergenceDriver's
// criteria. The list holds a sim_core::TxnSummary per transaction, not the transaction itself.

enum class EventType {
    TxnArrival,
    RequestRead_Local,
    RequestWrite_Local,
    RequestCommit_Local,
    RequestCommit_Remote,
    Commit,
    Abort,
    AbortRateSaturationCheck,
    StabilityCheck,
    RoTxnArrival,  ///< A new txn on the separate RO stream (sim_core::TxnStreams).
    SnapshotRelease  ///< A PREPARED writer's release is known in every region; wakes its snapshot dependents.
};

struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
    uint32_t region_id{0};

    bool operator>(const Event& other) const {
        return timestamp > other.timestamp;
    }
};



using SimulationStatus = sim_core::SimulationStatus;


static constexpr double kMaxSimulationTimeMs = 50000.0;

class Simulator : public sim_core::ConvergenceDriver<Simulator> {
public:
    using SummaryPtr = std::unique_ptr<sim_core::TxnSummary>;

    static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
    static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;
    static constexpr double kStabilityWindowMs = 5000.0;
    static constexpr double kStabilityCheckIntervalMs = 1000.0;

    const Workload& workload;
    ConcurrencyController cc;
    const double max_simulation_time_ms;

    Simulator(const Workload& wl)
        : sim_core::ConvergenceDriver<Simulator>(sim_core::convergence_presets::FamilyA()),
          workload(wl), cc(wl.db, wl.kWRTTMs, wl.mrr_stall_snapshot_on_prepared),
          max_simulation_time_ms(MaxSimulationTimeMs(wl, kMaxSimulationTimeMs)),
          // From its earliest T_start (back-dated by WRTT/2) or last wake-up, an attempt is woken,
          // commits or is aborted everywhere within WRTT/2 + read + compute + write + 1 ms + 2 x
          // WRTT/2 + replication, a PREPARED blocker resolving within the last 1 WRTT +
          // replication; doubled as a buffer.
          max_active_attempt_age_ms_(2.0 * (((wl.multi_region_replication || wl.ro_multi_region_replication) ? 2.5 : 1.5) * wl.kWRTTMs +
                                            wl.read_time_ms + wl.compute_time_ms + wl.write_time_ms + 1.0)) {}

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

    /// Waiting-queue sampling is not implemented for Sunstorm.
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

            // SnapshotRelease carries the writer, which may have aborted.
            if (event.type != EventType::TxnArrival &&
                event.type != EventType::RoTxnArrival &&
                event.type != EventType::AbortRateSaturationCheck &&
                event.type != EventType::StabilityCheck &&
                event.type != EventType::SnapshotRelease) {
                if (!event.txn || event.txn->status == TxnStatus::ABORTED) {
                    continue;
                }
            }

            switch (event.type) {
                case EventType::TxnArrival:
                case EventType::RoTxnArrival: {
                    // A retry arrives as a TxnArrival carrying its txn; a new txn carries none.
                    std::shared_ptr<Transaction> txn = event.txn;
                    if (!txn) {
                        const bool ro_stream = event.type == EventType::RoTxnArrival;
                        txn = std::make_shared<Transaction>(
                            ro_stream ? workload.GetNextRoTxn(current_time_) : workload.GetNextTxn(current_time_));
                        AddSummary(*txn);

                        const double tps = ro_stream ? workload.streams().RoTxnPerSecond()
                                                     : workload.streams().RwTxnPerSecond();
                        if (tps > 0.0) {
                            double inter_arrival_ms = 1000.0 / tps;
                            double next_arrival = current_time_ + inter_arrival_ms;
                            events_.push(Event{next_arrival, event.type, nullptr});
                        }
                    }

                    // 0 for a single-region write-only txn: its snapshot is taken on arrival.
                    double half_read_time = workload.ReadTimeMs(*txn) / 2.0;
                    events_.push(Event{current_time_ + half_read_time, EventType::RequestRead_Local, txn});
                    break;
                }

                case EventType::RequestRead_Local: {
                    RequestReadLocal(event.txn);
                    break;
                }

                case EventType::SnapshotRelease: {
                    for (const auto& dependent : std::exchange(event.txn->snapshot_dependents, {})) {
                        dependent->last_woken_ms = current_time_;
                        if (--dependent->pending_snapshot_blockers == 0) RequestReadLocal(dependent);
                    }
                    break;
                }

                case EventType::RequestWrite_Local: {
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestWrite_Local(txn, current_time_);
                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status_known_to_region[txn->home_region_id] != TxnStatus::ABORTED) {
                        events_.push(Event{current_time_ + 1.0, EventType::RequestCommit_Local, txn});
                    }
                    break;
                }

                case EventType::RequestCommit_Local: {
                    RequestCommitLocal(event.txn);
                    break;
                }

                case EventType::RequestCommit_Remote: {
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestCommit_Remote(txn, current_time_);

                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status == TxnStatus::PREPARED) {
                        events_.push(Event{current_time_ + MultiRegionCommitDelayMs(*txn), EventType::Commit, txn});
                    }
                    break;
                }

                case EventType::Abort: {
                    AbortTxn(event.txn);
                    break;
                }

                case EventType::Commit: {
                    if (event.txn->status == TxnStatus::PREPARED) {
                        CommitTxn(event.txn);
                    }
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

            RevalidateWokenWaiters();

            // A txn finishing may have been the last to overlap some committed readers. A txn
            // arriving later can still back-date a remote snapshot by WRTT/2, hence the margin.
            if (active_txns_.PopFinished() > 0) {
                cc.CleanupSireadLocks(std::min(active_txns_.EarliestTStartMs(),
                                               current_time_ - 0.5 * workload.kWRTTMs));
            }
            CheckNoStaleActiveAttempt();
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

    /// An attempt without progress for longer than this has lost its finishing event or wake-up:
    /// it would pin every later attempt and SIREAD lock in memory, so the run stops instead. Waits
    /// can chain without bound, so progress is measured from the last wake-up.
    const double max_active_attempt_age_ms_;

    /// @throws std::logic_error if the earliest active attempt made no progress for longer than
    /// max_active_attempt_age_ms_.
    void CheckNoStaleActiveAttempt() const {
        const Transaction* oldest = active_txns_.Earliest();
        if (!oldest) return;
        const double age_ms =
            current_time_ - std::max(active_txns_.EarliestTStartMs(), oldest->last_woken_ms);
        if (age_ms <= max_active_attempt_age_ms_) return;
        std::string regions;
        for (TxnStatus s : oldest->status_known_to_region) regions += std::to_string(static_cast<int>(s));
        throw std::logic_error("Attempt " + std::to_string(oldest->attempt_count) + " of txn " +
                               std::to_string(oldest->txn_id) + " still active after " +
                               std::to_string(age_ms) + " ms (limit " +
                               std::to_string(max_active_attempt_age_ms_) + " ms) at t=" +
                               std::to_string(current_time_) + " ms; status " +
                               std::to_string(static_cast<int>(oldest->status)) + ", per region " + regions);
    }

    SimulationStatus status_{SimulationStatus::NOT_CONVERGED};
    double current_time_{0.0};
    /// The window the results are reported over.
    double t_start_{0.0};
    double t_end_{0.0};
    size_t total_aborts_count_{0};

    /// One entry per transaction, for the whole run: the outcome of its latest attempt. The
    /// Transaction object itself lives only while events or the concurrency controller hold it.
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

    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> events_;
    /// Every attempt that has taken its snapshot and not finished, by its earliest T_start over
    /// all regions (PR_Siread.md).
    sim_core::ActiveTxnsByTStart<Transaction> active_txns_;

    /// From the moment a txn is PREPARED in all regions to its commit at home: replication of the
    /// PREPARED state, if enabled, then the votes' trip home.
    double MultiRegionCommitDelayMs(const Transaction& txn) const {
        return ReplicationDelayMs(txn) + 0.5 * workload.kWRTTMs;
    }

    /// 1 WRTT if txn's PREPARED state is replicated; a read-only txn follows its own flag.
    double ReplicationDelayMs(const Transaction& txn) const {
        const bool replicated = txn.write_keys.empty() ? workload.ro_multi_region_replication
                                                       : workload.multi_region_replication;
        return replicated ? workload.kWRTTMs : 0.0;
    }

    /// Takes txn's snapshot and reads at home, unless its home knows of a PREPARED writer on a
    /// remote read key: then txn stalls until every such writer's SnapshotRelease. One round only,
    /// so a reader on hot keys cannot starve.
    void RequestReadLocal(const std::shared_ptr<Transaction>& txn) {
        if (workload.mrr_stall_snapshot_on_prepared && !txn->stalled_once) {
            const auto blockers = cc.KnownPreparedRemoteWriters(txn, current_time_);
            if (!blockers.empty()) {
                // Seen by the watchdog while stalled; now - WRTT/2 bounds its eventual T_start from below.
                txn->stalled_once = true;
                active_txns_.Add(txn, current_time_ - 0.5 * workload.kWRTTMs);
                txn->pending_snapshot_blockers = static_cast<int>(blockers.size());
                for (const PreparedWriter* entry : blockers) entry->txn->snapshot_dependents.push_back(txn);
                return;
            }
        }

        auto aborted_txns_map = cc.RequestRead_Local(txn, current_time_);
        active_txns_.Add(txn, txn->EarliestTStartMs());
        ProcessAbortedTransactions(aborted_txns_map);

        if (txn->status_known_to_region[txn->home_region_id] != TxnStatus::ABORTED) {
            // Read part is 0 for a single-region write-only txn.
            double delay = (workload.ReadTimeMs(*txn) / 2.0) + workload.compute_time_ms;
            events_.push(Event{current_time_ + delay, EventType::RequestWrite_Local, txn});
        }
    }

    void CommitTxn(const std::shared_ptr<Transaction>& txn) {
        cc.Commit(txn, current_time_);
        // No disk write for a read-only txn.
        txn->end_timestamp = current_time_ + workload.WriteTimeMs(*txn);
        SummaryOf(*txn).end_timestamp = txn->end_timestamp;
        ScheduleSnapshotRelease(txn);
    }

    void AbortTxn(const std::shared_ptr<Transaction>& txn) {
        cc.Abort(txn, current_time_);
        ScheduleSnapshotRelease(txn);
    }

    /// Readers stalled on txn, all remote, learn of its commit or abort WRTT/2 later. Scheduled
    /// even with no dependents yet: readers may still join them until then.
    void ScheduleSnapshotRelease(const std::shared_ptr<Transaction>& txn) {
        if (!txn->prepared_somewhere) return;
        events_.push(Event{current_time_ + 0.5 * workload.kWRTTMs, EventType::SnapshotRelease, txn});
    }

    /// Validates txn at home: a single-region txn commits at once, or after replicating its
    /// PREPARED state; a multi-region one goes on to remote validation, while its home state
    /// replicates in parallel. A txn queued behind a PREPARED writer waits to be woken.
    void RequestCommitLocal(const std::shared_ptr<Transaction>& txn) {
        auto aborted_txns_map = cc.RequestCommit_Local(txn, current_time_);

        ProcessAbortedTransactions(aborted_txns_map);

        if (txn->status_known_to_region[txn->home_region_id] == TxnStatus::ABORTED ||
            txn->waiting_for_writers[txn->home_region_id]) {
            return;
        }
        if (!txn->is_multi_region && ReplicationDelayMs(*txn) > 0.0) {
            events_.push(Event{current_time_ + ReplicationDelayMs(*txn), EventType::Commit, txn});
        } else if (!txn->is_multi_region) {
            CommitTxn(txn);
        } else {
            double t_remote_event = current_time_ + 0.5 * workload.kWRTTMs;
            events_.push(Event{t_remote_event, EventType::RequestCommit_Remote, txn});
        }
    }

    /// Resumes txn's validation in remote region @p region_id; its vote reaches home
    /// MultiRegionCommitDelayMs() later.
    void RevalidateRemoteRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        ProcessAbortedTransactions(cc.RevalidateRemoteRegion(txn, region_id, current_time_));
        if (txn->status == TxnStatus::PREPARED) {
            events_.push(Event{current_time_ + MultiRegionCommitDelayMs(*txn), EventType::Commit, txn});
        }
    }

    /// Validates woken waiters again, now and in queue order, in the region they waited in: one
    /// that commits releases its keys, and the waiters it wakes follow it. After a commit every
    /// waiter loses; after an abort the first eligible one takes the key.
    void RevalidateWokenWaiters() {
        for (auto woken = cc.TakeWokenWaiters(); !woken.empty(); woken = cc.TakeWokenWaiters()) {
            for (const auto& [txn, region] : woken) {
                if (!txn->waiting_for_writers[region] || txn->abort_handled ||
                    txn->status_known_to_region[region] != TxnStatus::ACTIVE) {
                    continue;
                }
                txn->waiting_for_writers[region] = false;
                txn->last_woken_ms = current_time_;
                if (region == txn->home_region_id) {
                    RequestCommitLocal(txn);
                } else {
                    RevalidateRemoteRegion(txn, region);
                }
            }
        }
    }

    void ProcessAbortedTransactions(const AbortMap& aborted_txns_map) {
        for (const auto& [attempt, entry] : aborted_txns_map) {
            const auto& ab = entry.txn;
            // Already aborted in another region: this region's locks are released, nothing more.
            if (ab->abort_handled) continue;
            ab->abort_handled = true;
            const auto& abort_regions = entry.regions;
            uint32_t home = ab->home_region_id;
            total_aborts_count_++;

            bool aborted_at_home = (abort_regions.count(home) > 0);

            if (!ab->is_multi_region) {
                AbortTxn(ab);
            } else {
                events_.push(Event{current_time_ + 0.5 * workload.kWRTTMs, EventType::Abort, ab});
            }

            auto& summary = SummaryOf(*ab);
            if (workload.restart_aborted_txns) {
                double retry_delay = aborted_at_home ? 1.0 : (0.5 * workload.kWRTTMs + 1.0);
                double retry_time = current_time_ + retry_delay;
                auto new_txn = Transaction::CreateRetryTxn(ab, retry_time);
                // The summary moves on to the retry at once, so it always describes the latest attempt.
                summary.attempt_count = new_txn->attempt_count;
                events_.push(Event{retry_time, EventType::TxnArrival, new_txn});
            } else {
                // Over for good, so no longer in flight: t_completed must be able to pass it.
                summary.is_aborted = true;
                summary.end_timestamp = current_time_;
            }
        }
    }
};

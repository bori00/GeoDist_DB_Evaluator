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
#include "LatencyCalculator.h"
#include "SSIManager.h"
#include "Workload.h"

#include "simulations/core/core/ActiveTxnsByTStart.h"
#include "simulations/core/core/FamilyBSimulatorBase.h"

#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/SimulationStatus.h"
#include "simulations/core/utils/TrendAnalysis.h"

// DataPoint and the trend-analysis helpers used to be defined here, duplicated
// verbatim across all five simulators. They now live in sim_core/utils/.
// These using-declarations keep the unqualified call sites in this file unchanged.
using sim_core::DataPoint;
using sim_core::aggregate_into_time_buckets;
using sim_core::is_significantly_increasing_time_aware;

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



// SimulationStatus was one of three identical enums; the canonical
// definition now lives in sim_core/utils/SimulationStatus.h. The alias and
// forwarding function keep every existing call site in this file unchanged.
using sim_core::AttemptRecord;
using sim_core::AttemptStat;

using SimulationStatus = sim_core::SimulationStatus;


static constexpr double kMaxSimulationTimeMs = 80000.0;

class Simulator : public sim_core::FamilyBSimulatorBase<Simulator, Workload> {
public:
    SSIManager ssi_manager;
    const double max_simulation_time_ms;

    Simulator(const Workload& wl)
        : sim_core::FamilyBSimulatorBase<Simulator, Workload>(wl), ssi_manager(wl.db),
          max_simulation_time_ms(MaxSimulationTimeMs(wl, kMaxSimulationTimeMs)) {}


    double GetUnfinishedAttempt1TimespanEnd() const {
        while (!initial_txns_.empty() &&
               attempt1_finished_txn_ids_.find(initial_txns_.front().first) != attempt1_finished_txn_ids_.end()) {
            attempt1_finished_txn_ids_.erase(initial_txns_.front().first);
            initial_txns_.pop_front();
        }

        if (!initial_txns_.empty()) {
            std::cout << "Fist unfinished " << initial_txns_.front().second << std::endl;
            return initial_txns_.front().second - 1.0;
        }

        return current_time_;
    }






    bool ExportAbortRatesCsv(const std::string& csv_filepath) const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open abort rates CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,attempt,abort_probability\n";
        }

        auto stats = ComputeAttemptAbortRates();
        for (const auto& stat : stats) {
            file << workload.name << ","
                 << stat.category_index << ","
                 << stat.attempt_count << ","
                 << stat.abort_rate << "\n";
        }

        file.close();
        return true;
    }

    std::vector<OverallLatencyResult> ComputeOverallLatencies() const {
        return LatencyCalculator::CalculateWorkloadLatencies(
            workload, FirstAttemptAbortRates(), LatencyIsUnbounded());
    }

    bool ExportLatenciesCsv(const std::string& filepath) const {
        auto latencies = ComputeOverallLatencies();
        return LatencyCalculator::ExportLatenciesCsv(filepath, workload.name, latencies);
    }

    bool ExportStatusCsv(const std::string& csv_filepath) const {
        bool needs_header = !std::filesystem::exists(csv_filepath) || std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open status CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,status\n";
        }

        file << workload.name << "," << sim_core::SimulationStatusToString(status_) << "\n";

        file.close();
        return true;
    }


    void Run() {
        current_time_ = 0.0;
        converged_t_start_ = 0.0;
        converged_t_end_ = 0.0;
        saturated_t_start_ = 0.0;
        saturated_t_end_ = 0.0;
        throughput_unfulfilled_t_start_ = 0.0;
        throughput_unfulfilled_t_end_ = 0.0;
        status_ = SimulationStatus::NOT_CONVERGED;
        initial_txns_.clear();
        attempt1_finished_txn_ids_.clear();
        attempt_records_.clear();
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

        while (!events_.empty() && status_ == SimulationStatus::NOT_CONVERGED) {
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
                    initial_txns_.push_back({txn->txn_id, txn->original_start_time_ms});

                    const double tps = ro_stream ? workload.streams().RoTxnPerSecond()
                                                 : workload.streams().RwTxnPerSecond();
                    if (tps > 0.0) {
                        double inter_arrival_ms = 1000.0 / tps;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        events_.push(Event{next_arrival, event.type, nullptr});
                    }

                    // 0 for a write-only txn.
                    double half_read_time = workload.ReadTimeMs(*txn) / 2.0;
                    events_.push(Event{current_time_ + half_read_time, EventType::ReadLocksPhase, txn});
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
                        txn->end_timestamp = current_time_;
                        ssi_manager.FlagReadersOfCommittedWriter(txn);
                        txn->in_RW_conflicts.clear();
                        ssi_manager.releaseLocksOnCommit(txn);

                        if (txn->attempt_count == 1) {
                            attempt1_finished_txn_ids_.insert(txn->txn_id);
                        }

                        attempt_records_.push_back(AttemptRecord{
                            txn->start_timestamp,
                            current_time_,
                            txn->category_index,
                            txn->attempt_count,
                            false
                        });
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
                        ab->original_start_time_ms
                    );
                    new_txn->attempt_count = ab->attempt_count + 1;


                    // 0 for a write-only txn.
                    double half_read_time = workload.ReadTimeMs(*new_txn) / 2.0;
                    events_.push(Event{current_time_ + half_read_time, EventType::ReadLocksPhase, new_txn});
                    break;
                }

                case EventType::AbortRateSaturationCheck: {
                    if (CheckAbortRateSaturation()) {
                        status_ = SimulationStatus::ABORT_SATURATED;
                        break;
                    }
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(Event{next_check, EventType::AbortRateSaturationCheck, nullptr});
                    break;
                }

                case EventType::StabilityCheck: {
                    // TEMPORARY DIAGNOSTIC -- strip before committing.
                    std::cerr << "[SIM] t=" << current_time_
                              << " attempts=" << attempt_records_.size()
                              << " events=" << events_.size() << std::endl;
                    double tu_t_start = 0.0;
                    double tu_t_end = 0.0;
                    if (CheckThroughputUnfulfilled(tu_t_start, tu_t_end)) {
                        status_ = SimulationStatus::THROUGHPUT_UNFULFILLED;
                        throughput_unfulfilled_t_start_ = tu_t_start;
                        throughput_unfulfilled_t_end_ = tu_t_end;
                        break;
                    }
                    double conv_t_start = 0.0;
                    double conv_t_end = 0.0;
                    if (CheckConvergence(conv_t_start, conv_t_end)) {
                        status_ = SimulationStatus::CONVERGED;
                        converged_t_start_ = conv_t_start;
                        converged_t_end_ = conv_t_end;
                        break;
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
    }

private:
    mutable std::deque<std::pair<TxnId, double>> initial_txns_;
    mutable std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;
    /// Every attempt that has taken its snapshot and not finished, by T_start (PR_Siread.md).
    sim_core::ActiveTxnsByTStart<Transaction> active_txns_;

    void ScheduleRetry(const std::shared_ptr<Transaction>& txn) {
        txn->in_RW_conflicts.clear();
        ssi_manager.releaseLocksOnAbort(txn);
        if (txn->attempt_count == 1) {
            attempt1_finished_txn_ids_.insert(txn->txn_id);
        }

        attempt_records_.push_back(AttemptRecord{
            txn->start_timestamp,
            current_time_,
            txn->category_index,
            txn->attempt_count,
            true
        });

        if (!workload.restart_aborted_txns) return;

        txn->status = TxnStatus::ABORTED;
        txn->is_aborted = true;

        double retry_time = current_time_ + 1.0;
        events_.push(Event{retry_time, EventType::TxnRetryArrival, txn});
    }
};

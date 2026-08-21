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
#include "SSILatencyCalculator.h"
#include "SSIManager.h"
#include "Workload.h"

#include "sim_core/core/FamilyBSimulatorBase.h"

#include "sim_core/utils/DataPoint.h"
#include "sim_core/utils/SimulationStatus.h"
#include "sim_core/utils/TrendAnalysis.h"

// DataPoint and the trend-analysis helpers used to be defined here, duplicated
// verbatim across all five simulators. They now live in sim_core/utils/.
// These using-declarations keep the unqualified call sites in this file unchanged.
using sim_core::DataPoint;
using sim_core::aggregate_into_time_buckets;
using sim_core::is_significantly_increasing_time_aware;

enum class SSIEventType {
    TxnArrival,
    ReadLocksPhase,
    WriteLocksPhase,
    CommitPhase,
    DurableCommitDone,
    TxnRetryArrival,
    AbortRateSaturationCheck,
    StabilityCheck
};

struct SSIEvent {
    double timestamp{0.0};
    SSIEventType type{SSIEventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

struct SSIEventPriorityCompare {
    bool operator()(const SSIEvent& a, const SSIEvent& b) const {
        return a.timestamp > b.timestamp;
    }
};



// SSISimulationStatus was one of three identical enums; the canonical
// definition now lives in sim_core/utils/SimulationStatus.h. The alias and
// forwarding function keep every existing call site in this file unchanged.
using sim_core::AttemptRecord;
using sim_core::AttemptStat;

using SSISimulationStatus = sim_core::SimulationStatus;

inline std::string SSISimulationStatusToString(SSISimulationStatus status) {
    return sim_core::SimulationStatusToString(status);
}

static constexpr double kMaxSimulationTimeMs = 80000.0;

class SSISimulator : public sim_core::FamilyBSimulatorBase<SSISimulator, Workload> {
public:
    SSIManager ssi_manager;
    const double max_simulation_time_ms;

    SSISimulator(const Workload& wl)
        : sim_core::FamilyBSimulatorBase<SSISimulator, Workload>(wl), ssi_manager(wl.db),
          max_simulation_time_ms((wl.kTxnPerSecond > 0.0) ? std::max((1000.0 / wl.kTxnPerSecond) * 1000.0, kMaxSimulationTimeMs) : kMaxSimulationTimeMs) {}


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

    std::vector<SSIOverallLatencyResult> ComputeOverallLatencies() const {
        auto stats = ComputeAttemptAbortRates();
        std::vector<double> first_attempt_abort_rates(workload.categories.size(), 0.0);

        for (const auto& stat : stats) {
            if (stat.attempt_count == 1 && stat.category_index < first_attempt_abort_rates.size()) {
                first_attempt_abort_rates[stat.category_index] = stat.abort_rate;
            }
        }

        bool is_saturated = (status_ == SSISimulationStatus::ABORT_SATURATED);
        return SSILatencyCalculator::CalculateWorkloadLatencies(
            workload, first_attempt_abort_rates, is_saturated);
    }

    bool ExportLatenciesCsv(const std::string& filepath) const {
        auto latencies = ComputeOverallLatencies();
        return SSILatencyCalculator::ExportLatenciesCsv(filepath, workload.name, latencies);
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

        file << workload.name << "," << SSISimulationStatusToString(status_) << "\n";

        file.close();
        return true;
    }


    void Run() {
        current_time_ = 0.0;
        converged_t_start_ = 0.0;
        converged_t_end_ = 0.0;
        saturated_t_start_ = 0.0;
        saturated_t_end_ = 0.0;
        status_ = SSISimulationStatus::NOT_CONVERGED;
        initial_txns_.clear();
        attempt1_finished_txn_ids_.clear();
        attempt_records_.clear();

        while (!events_.empty()) {
            events_.pop();
        }

        events_.push(SSIEvent{0.0, SSIEventType::TxnArrival, nullptr});
        events_.push(SSIEvent{kAbortRateSaturationCheckIntervalMs, SSIEventType::AbortRateSaturationCheck, nullptr});
        events_.push(SSIEvent{1000.0 + kStabilityWindowMs, SSIEventType::StabilityCheck, nullptr});

        while (!events_.empty() && status_ == SSISimulationStatus::NOT_CONVERGED) {
            SSIEvent event = events_.top();
            events_.pop();

            if (event.timestamp > max_simulation_time_ms) {
                break;
            }

            current_time_ = event.timestamp;

            if (event.type != SSIEventType::TxnArrival &&
                event.type != SSIEventType::TxnRetryArrival &&
                event.type != SSIEventType::AbortRateSaturationCheck &&
                event.type != SSIEventType::StabilityCheck) {
                if (!event.txn || event.txn->status == TxnStatus::ABORTED) {
                    continue;
                }
            }

            switch (event.type) {
                case SSIEventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    initial_txns_.push_back({txn->txn_id, txn->original_start_time_ms});

                    if (workload.kTxnPerSecond > 0.0) {
                        double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        events_.push(SSIEvent{next_arrival, SSIEventType::TxnArrival, nullptr});
                    }

                    double half_read_time = workload.read_time_ms / 2.0;
                    events_.push(SSIEvent{current_time_ + half_read_time, SSIEventType::ReadLocksPhase, txn});
                    break;
                }

                case SSIEventType::ReadLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.readRequest(txn);

                    if (txn->status != TxnStatus::ABORTED) {
                        double delay = (workload.read_time_ms / 2.0) + workload.compute_time_ms;
                        events_.push(SSIEvent{current_time_ + delay, SSIEventType::WriteLocksPhase, txn});
                    }
                    break;
                }

                case SSIEventType::WriteLocksPhase: {
                    auto txn = event.txn;
                    ssi_manager.writeRequest(txn);

                    if (txn->status != TxnStatus::ABORTED) {
                        events_.push(SSIEvent{current_time_ + 1.0, SSIEventType::CommitPhase, txn});
                    }
                    break;
                }

                case SSIEventType::CommitPhase: {
                    auto txn = event.txn;
                    auto aborted_txns = ssi_manager.commitRequest(txn);

                    for (const auto& ab : aborted_txns) {
                        if (ab) {
                            ScheduleRetry(ab);
                        }
                    }

                    if (txn->status == TxnStatus::PREPARED) {
                        events_.push(SSIEvent{current_time_ + workload.write_time_ms, SSIEventType::DurableCommitDone, txn});
                    }
                    break;
                }

                case SSIEventType::DurableCommitDone: {
                    auto txn = event.txn;
                    if (txn->status == TxnStatus::PREPARED) {
                        txn->status = TxnStatus::COMMITTED;
                        txn->end_timestamp = current_time_;
                        txn->in_RW_conflicts.clear();
                        ssi_manager.releaseLocks(txn);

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

                case SSIEventType::TxnRetryArrival: {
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


                    double half_read_time = workload.read_time_ms / 2.0;
                    events_.push(SSIEvent{current_time_ + half_read_time, SSIEventType::ReadLocksPhase, new_txn});
                    break;
                }

                case SSIEventType::AbortRateSaturationCheck: {
                    if (CheckAbortRateSaturation()) {
                        status_ = SSISimulationStatus::ABORT_SATURATED;
                        break;
                    }
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(SSIEvent{next_check, SSIEventType::AbortRateSaturationCheck, nullptr});
                    break;
                }

                case SSIEventType::StabilityCheck: {
                    double conv_t_start = 0.0;
                    double conv_t_end = 0.0;
                    if (CheckConvergence(conv_t_start, conv_t_end)) {
                        status_ = SSISimulationStatus::CONVERGED;
                        converged_t_start_ = conv_t_start;
                        converged_t_end_ = conv_t_end;
                        break;
                    }
                    double next_check = current_time_ + kStabilityCheckIntervalMs;
                    events_.push(SSIEvent{next_check, SSIEventType::StabilityCheck, nullptr});
                    break;
                }
            }
        }
    }

private:
    mutable std::deque<std::pair<TxnId, double>> initial_txns_;
    mutable std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<SSIEvent, std::vector<SSIEvent>, SSIEventPriorityCompare> events_;

    void ScheduleRetry(const std::shared_ptr<Transaction>& txn) {
        txn->in_RW_conflicts.clear();
        ssi_manager.releaseLocks(txn);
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
        events_.push(SSIEvent{retry_time, SSIEventType::TxnRetryArrival, txn});
    }
};

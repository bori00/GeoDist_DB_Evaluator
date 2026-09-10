#pragma once

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <vector>
#include "AdjudicatorSystem.h"
#include "Transaction.h"
#include "Workload.h"
#include "LatencyCalculator.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <utility>
#include <unordered_set>
#include <cmath>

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

/**
 * @brief Discrete-event types processed in the DSQL simulation event loop.
 */
enum class EventType {
    TxnArrival,                 ///< New transaction arrival
    PreCommitDecideDone,        ///< 2PC pre-commit decision completed
    TxnRetryArrival,            ///< Retried transaction arrival after abort delay
    AbortRateSaturationCheck,   ///< Periodic saturation check (every 500ms)
    StabilityCheck              ///< Periodic stability and trend convergence check (every 1000ms)
};

/**
 * @brief Represents a single discrete event scheduled in the simulator's priority queue.
 */
struct Event {
    double timestamp{0.0};
    EventType type{EventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
};

/**
 * @brief Min-heap comparator for Event ordering by ascending timestamp.
 */
struct EventPriorityCompare {
    bool operator()(const Event& a, const Event& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

/**
 * @brief Tracks execution details of a single transaction attempt.
 */

/**
 * @brief Summarizes attempt-level statistics for a transaction category.
 */

// SimulationStatus was one of three identical enums; the canonical
// definition now lives in sim_core/utils/SimulationStatus.h. The alias and
// forwarding function keep every existing call site in this file unchanged.
using sim_core::AttemptRecord;
using sim_core::AttemptStat;

using SimulationStatus = sim_core::SimulationStatus;


static constexpr double kMaxSimulationTimeMs = 50000.0;

/**
 * @brief Main discrete-event simulator for DSQL (Distributed SQL 2PC).
 */
class Simulator : public sim_core::FamilyBSimulatorBase<Simulator, Workload> {
public:
    AdjudicatorSystem adjudicator;
    const double max_simulation_time_ms;

    Simulator(const Workload& wl)
        : sim_core::FamilyBSimulatorBase<Simulator, Workload>(wl), adjudicator(wl),
          max_simulation_time_ms((wl.kTxnPerSecond > 0.0) ? std::max((1000.0 / wl.kTxnPerSecond) * 1000.0, 50000.0) : 50000.0) {}


    const std::vector<std::shared_ptr<Transaction>>& GetTransactions() const {
        return transactions_;
    }

    /**
     * @brief Computes the latest start time of any initial transaction that has not completed attempt 1 yet.
     * @return T_end timestamp (1ms before latest unfinished initial attempt start, or current_time_ if all completed).
     */
    double GetUnfinishedAttempt1TimespanEnd() const {
        // Bound by the EARLIEST unfinished first attempt, matching SSI and
        // Sunstorm: everything strictly before it has a resolved first attempt.
        // This previously took the maximum, which put window_end near the current
        // time and swept unresolved first attempts into the abort-rate window,
        // where they counted as non-aborts and diluted the measured rate.
        bool found = false;
        double earliest_unfinished_start_time = 0.0;
        for (const auto& txn : initial_txns_) {
            if (attempt1_finished_txn_ids_.find(txn->txn_id) == attempt1_finished_txn_ids_.end()) {
                if (!found || txn->original_start_time_ms < earliest_unfinished_start_time) {
                    earliest_unfinished_start_time = txn->original_start_time_ms;
                    found = true;
                }
            }
        }

        if (found) {
            return earliest_unfinished_start_time - 1.0;
        }
        return current_time_;
    }






    /**
     * @brief Exports attempt-level transaction abort rates per category to CSV (abort_results.csv).
     * @param csv_filepath Output path of the CSV file.
     * @return True if export succeeded; false otherwise.
     */
    bool ExportAbortRatesCsv(const std::string& csv_filepath) const {
        if (!csv_filepath.empty()) {
            std::filesystem::path p(csv_filepath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        }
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

    /**
     * @brief Exports the simulation status (CONVERGED, ABORT_SATURATED, NOT_CONVERGED) to CSV (status_results.csv).
     * @param csv_filepath Output path of the status CSV file.
     * @return True if export succeeded; false otherwise.
     */
    bool ExportStatusCsv(const std::string& csv_filepath) const {
        if (!csv_filepath.empty()) {
            std::filesystem::path p(csv_filepath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        }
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

    /**
     * @brief Computes overall latency distributions for each transaction category using LatencyCalculator.
     * @return Vector of OverallLatencyResult.
     */
    std::vector<OverallLatencyResult> ComputeOverallLatencies() const {
        return LatencyCalculator::CalculateWorkloadLatencies(
            workload, FirstAttemptAbortRates(), LatencyIsUnbounded());
    }

    /**
     * @brief Exports calculated overall latencies per category to CSV (latency_results.csv).
     * @param csv_filepath Output path of the latency CSV file.
     * @return True if export succeeded; false otherwise.
     */
    bool ExportLatenciesCsv(const std::string& csv_filepath) const {
        auto latencies = ComputeOverallLatencies();
        return LatencyCalculator::ExportLatenciesCsv(csv_filepath, workload.name, latencies);
    }


    /**
     * @brief Runs the main discrete-event simulation until convergence, abort saturation, max time, or queue depletion.
     */
    void Run() {
        current_time_ = 0.0;
        converged_t_start_ = 0.0;
        converged_t_end_ = 0.0;
        saturated_t_start_ = 0.0;
        saturated_t_end_ = 0.0;
        throughput_unfulfilled_t_start_ = 0.0;
        throughput_unfulfilled_t_end_ = 0.0;
        status_ = SimulationStatus::NOT_CONVERGED;
        transactions_.clear();
        initial_txns_.clear();
        attempt1_finished_txn_ids_.clear();
        attempt_records_.clear();

        while (!events_.empty()) {
            events_.pop();
        }

        // Schedule initial transaction arrival at t = 0.0
        events_.push(Event{0.0, EventType::TxnArrival, nullptr});
        // Schedule periodic saturation check starting at kAbortRateSaturationCheckIntervalMs
        events_.push(Event{kAbortRateSaturationCheckIntervalMs, EventType::AbortRateSaturationCheck, nullptr});
        // Schedule periodic stability check starting at 1000.0 + kStabilityWindowMs
        events_.push(Event{1000.0 + kStabilityWindowMs, EventType::StabilityCheck, nullptr});

        while (!events_.empty() && status_ == SimulationStatus::NOT_CONVERGED) {
            Event event = events_.top();
            events_.pop();

            if (event.timestamp > max_simulation_time_ms) {
                break;
            }

            current_time_ = event.timestamp;

            switch (event.type) {
                case EventType::TxnArrival: {
                    auto txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    initial_txns_.push_back(txn);

                    // Schedule next transaction arrival if within min_simulation_duration_ms
                    if (workload.kTxnPerSecond > 0.0) {
                        double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        events_.push(Event{next_arrival, EventType::TxnArrival, nullptr});
                    }

                    // Reads stall until storage is complete up to the read timestamp, then the
                    // transaction executes for pre_commit_decide_latency_ms.
                    double read_stall_ms = ReadStallMs(*txn);
                    events_.push(Event{
                        current_time_ + read_stall_ms + txn->category.pre_commit_decide_latency_ms,
                        EventType::PreCommitDecideDone,
                        txn
                    });
                    break;
                }

                case EventType::PreCommitDecideDone: {
                    auto txn = event.txn;

                    bool success = adjudicator.AttemptCommit(*txn, current_time_);
                    if (success) {
                        // The confirmation reaches the QP post_commit_latency_ms after the
                        // decision; a writer's QP then waits for its commit timestamp to pass.
                        double confirmation_ms =
                            current_time_ + txn->category.post_commit_latency_ms;
                        double commit_wait_ms =
                            txn->t_commit
                                ? adjudicator.CommitWaitMs(*txn->t_commit,
                                                           txn->home_region_id, confirmation_ms)
                                : 0.0;
                        txn->end_timestamp = confirmation_ms + commit_wait_ms;
                        txn->is_aborted = false;
                    } else {
                        txn->is_aborted = true;
                        if (workload.restart_aborted_txns) {
                            double retry_time = current_time_ + txn->category.post_abort_latency_ms;
                            events_.push(Event{
                                retry_time,
                                EventType::TxnRetryArrival,
                                txn
                            });
                        }
                    }

                    if (txn->attempt_count == 1) {
                        attempt1_finished_txn_ids_.insert(txn->txn_id);
                    }

                    attempt_records_.push_back(AttemptRecord{
                        txn->start_timestamp,
                        current_time_,
                        txn->category_index,
                        txn->attempt_count,
                        !success
                    });

                    break;
                }

                case EventType::TxnRetryArrival: {
                    auto ab = event.txn;

                    // Reschedule transaction from the beginning
                    auto new_txn =
                        std::make_shared<Transaction>(workload.CreateRetryTxn(*ab, current_time_));

                    auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                    if (it != transactions_.end()) {
                        *it = new_txn;
                    } else {
                        transactions_.push_back(new_txn);
                    }

                    double read_stall_ms = ReadStallMs(*new_txn);
                    events_.push(Event{
                        current_time_ + read_stall_ms +
                            new_txn->category.pre_commit_decide_latency_ms,
                        EventType::PreCommitDecideDone,
                        new_txn
                    });
                    break;
                }

                case EventType::AbortRateSaturationCheck: {
                    if (CheckAbortRateSaturation()) {
                        status_ = SimulationStatus::ABORT_SATURATED;
                        break;
                    }
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(Event{
                        next_check,
                        EventType::AbortRateSaturationCheck,
                        nullptr
                    });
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
                    events_.push(Event{
                        next_check,
                        EventType::StabilityCheck,
                        nullptr
                    });
                    break;
                }
            }
        }
    }

private:
    /// A transaction without reads has nothing to wait for.
    double ReadStallMs(const Transaction& txn) const {
        if (txn.read_keys.empty()) return 0.0;
        return adjudicator.ReadStallMs(txn.t_read, current_time_);
    }

    std::vector<std::shared_ptr<Transaction>> transactions_;
    std::vector<std::shared_ptr<Transaction>> initial_txns_;
    std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<Event, std::vector<Event>, EventPriorityCompare> events_;

};

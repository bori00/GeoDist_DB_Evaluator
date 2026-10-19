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
#include "LatencyCalculator.h"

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
    RequestRead_Local,
    RequestWrite_Local,
    RequestCommit_Local,
    RequestCommit_Remote,
    Commit,
    Abort,
    AbortRateSaturationCheck,
    StabilityCheck,
    RoTxnArrival  ///< A new txn on the separate RO stream (sim_core::TxnStreams).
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



// SimulationStatus was one of three identical enums; the canonical
// definition now lives in sim_core/utils/SimulationStatus.h. The alias and
// forwarding function keep every existing call site in this file unchanged.
using sim_core::AttemptRecord;
using sim_core::AttemptStat;

using SimulationStatus = sim_core::SimulationStatus;


static constexpr double kMaxSimulationTimeMs = 50000.0;

class Simulator : public sim_core::FamilyBSimulatorBase<Simulator, Workload> {
public:
    ConcurrencyController cc;
    const double max_simulation_time_ms;

    Simulator(const Workload& wl)
        : sim_core::FamilyBSimulatorBase<Simulator, Workload>(wl), cc(wl.db, wl.kWRTTMs),
          max_simulation_time_ms(MaxSimulationTimeMs(wl, kMaxSimulationTimeMs)),
          // From its earliest T_start (back-dated by WRTT/2), an attempt commits or is aborted
          // everywhere within WRTT/2 + read + compute + 1 ms + 2 x WRTT/2; doubled as a buffer.
          max_active_attempt_age_ms_(2.0 * (1.5 * wl.kWRTTMs + wl.read_time_ms + wl.compute_time_ms +
                                            wl.write_time_ms + 1.0)) {}


    double GetUnfinishedAttempt1TimespanEnd() const {
        while (!initial_txns_.empty() &&
               attempt1_finished_txn_ids_.find(initial_txns_.front().first) != attempt1_finished_txn_ids_.end()) {
            attempt1_finished_txn_ids_.erase(initial_txns_.front().first);
            initial_txns_.pop_front();
        }

        if (!initial_txns_.empty()) {
            return initial_txns_.front().second - 1.0;
        }

        return current_time_;
    }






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
                event.type != EventType::AbortRateSaturationCheck &&
                event.type != EventType::StabilityCheck) {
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
                        initial_txns_.push_back({txn->txn_id, txn->original_start_time_ms});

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
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestRead_Local(txn, current_time_);
                    active_txns_.Add(txn, txn->EarliestTStartMs());
                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status_known_to_region[txn->home_region_id] != TxnStatus::ABORTED) {
                        // Read part is 0 for a single-region write-only txn.
                        double delay = (workload.ReadTimeMs(*txn) / 2.0) + workload.compute_time_ms;
                        events_.push(Event{current_time_ + delay, EventType::RequestWrite_Local, txn});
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
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestCommit_Local(txn);

                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status_known_to_region[txn->home_region_id] != TxnStatus::ABORTED) {
                        if (!txn->is_multi_region) {
                            cc.Commit(txn, current_time_);
                            // No disk write for a read-only txn.
                            txn->end_timestamp = current_time_ + workload.WriteTimeMs(*txn);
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
                        } else {
                            double t_remote_event = current_time_ + 0.5 * workload.kWRTTMs;
                            events_.push(Event{t_remote_event, EventType::RequestCommit_Remote, txn});
                        }
                    }
                    break;
                }

                case EventType::RequestCommit_Remote: {
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestCommit_Remote(txn, current_time_);

                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status == TxnStatus::PREPARED) {
                        double t_commit_event = current_time_ + 0.5 * workload.kWRTTMs;
                        events_.push(Event{t_commit_event, EventType::Commit, txn});
                    }
                    break;
                }

                case EventType::Abort: {
                    cc.Abort(event.txn);
                    break;
                }

                case EventType::Commit: {
                    auto txn = event.txn;
                    if (txn->status == TxnStatus::PREPARED) {
                        cc.Commit(txn, current_time_);
                        // No disk write for a read-only txn.
                        txn->end_timestamp = current_time_ + workload.WriteTimeMs(*txn);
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

            // A txn finishing may have been the last to overlap some committed readers. A txn
            // arriving later can still back-date a remote snapshot by WRTT/2, hence the margin.
            if (active_txns_.PopFinished() > 0) {
                cc.CleanupSireadLocks(std::min(active_txns_.EarliestTStartMs(),
                                               current_time_ - 0.5 * workload.kWRTTMs));
            }
            CheckNoStaleActiveAttempt();
        }
    }

private:
    /// An attempt active for longer than this has lost its finishing event: it would pin every
    /// later attempt and SIREAD lock in memory, so the run stops instead.
    const double max_active_attempt_age_ms_;

    /// @throws std::logic_error if the earliest active attempt is older than max_active_attempt_age_ms_.
    void CheckNoStaleActiveAttempt() const {
        const Transaction* oldest = active_txns_.Earliest();
        if (!oldest) return;
        const double age_ms = current_time_ - active_txns_.EarliestTStartMs();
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

    mutable std::deque<std::pair<TxnId, double>> initial_txns_;
    mutable std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> events_;
    /// Every attempt that has taken its snapshot and not finished, by its earliest T_start over
    /// all regions (PR_Siread.md).
    sim_core::ActiveTxnsByTStart<Transaction> active_txns_;

    void ProcessAbortedTransactions(const AbortMap& aborted_txns_map) {
        for (const auto& [attempt, entry] : aborted_txns_map) {
            const auto& ab = entry.txn;
            // Already aborted in another region: this region's locks are released, nothing more.
            if (ab->abort_handled) continue;
            ab->abort_handled = true;
            const auto& abort_regions = entry.regions;
            uint32_t home = ab->home_region_id;

            if (ab->attempt_count == 1) {
                attempt1_finished_txn_ids_.insert(ab->txn_id);
            }

            attempt_records_.push_back(AttemptRecord{
                ab->start_timestamp,
                current_time_,
                ab->category_index,
                ab->attempt_count,
                true
            });

            bool aborted_at_home = (abort_regions.count(home) > 0);

            if (!ab->is_multi_region) {
                cc.Abort(ab);
            } else {
                events_.push(Event{current_time_ + 0.5 * workload.kWRTTMs, EventType::Abort, ab});
            }

            if (workload.restart_aborted_txns) {
                double retry_delay = aborted_at_home ? 1.0 : (0.5 * workload.kWRTTMs + 1.0);
                double retry_time = current_time_ + retry_delay;
                auto new_txn = Transaction::CreateRetryTxn(ab, retry_time);
                events_.push(Event{retry_time, EventType::TxnArrival, new_txn});
            }
        }
    }
};

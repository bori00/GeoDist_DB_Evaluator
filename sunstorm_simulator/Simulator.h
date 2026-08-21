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
#include "ConcurrencyController.h"
#include "Workload.h"
#include "SunstormLatencyCalculator.h"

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

enum class SunstormEventType {
    TxnArrival,
    RequestRead_Local,
    RequestWrite_Local,
    RequestCommit_Local,
    RequestCommit_Remote,
    Commit,
    Abort,
    AbortRateSaturationCheck,
    StabilityCheck
};

struct SunstormEvent {
    double timestamp{0.0};
    SunstormEventType type{SunstormEventType::TxnArrival};
    std::shared_ptr<Transaction> txn{nullptr};
    uint32_t region_id{0};

    bool operator>(const SunstormEvent& other) const {
        return timestamp > other.timestamp;
    }
};



// SunstormSimulationStatus was one of three identical enums; the canonical
// definition now lives in sim_core/utils/SimulationStatus.h. The alias and
// forwarding function keep every existing call site in this file unchanged.
using sim_core::AttemptRecord;
using sim_core::AttemptStat;

using SunstormSimulationStatus = sim_core::SimulationStatus;

inline std::string SunstormSimulationStatusToString(SunstormSimulationStatus status) {
    return sim_core::SimulationStatusToString(status);
}

static constexpr double kMaxSimulationTimeMs = 50000.0;

class SunstormSimulator : public sim_core::FamilyBSimulatorBase<SunstormSimulator, Workload> {
public:
    ConcurrencyController cc;
    const double max_simulation_time_ms;

    SunstormSimulator(const Workload& wl)
        : sim_core::FamilyBSimulatorBase<SunstormSimulator, Workload>(wl), cc(wl.db, wl.kWRTTMs),
          max_simulation_time_ms((wl.kTxnPerSecond > 0.0) ? std::max((1000.0 / wl.kTxnPerSecond) * 1000.0, 50000.0) : 50000.0) {}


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

        file << workload.name << "," << SunstormSimulationStatusToString(status_) << "\n";

        file.close();
        return true;
    }

    /**
     * @brief Computes overall latency distributions for each transaction category using SunstormLatencyCalculator.
     * @return Vector of SunstormOverallLatencyResult.
     */
    std::vector<SunstormOverallLatencyResult> ComputeOverallLatencies() const {
        if (status_ == SunstormSimulationStatus::ABORT_SATURATED) {
            std::vector<double> abort_rates(workload.categories.size(), 1.0);
            return SunstormLatencyCalculator::CalculateWorkloadLatencies(workload, abort_rates, true);
        }

        std::vector<double> first_attempt_abort_rates(workload.categories.size(), 0.0);
        auto stats = ComputeAttemptAbortRates();
        for (const auto& stat : stats) {
            if (stat.attempt_count == 1 && stat.category_index < first_attempt_abort_rates.size()) {
                first_attempt_abort_rates[stat.category_index] = stat.abort_rate;
            }
        }

        return SunstormLatencyCalculator::CalculateWorkloadLatencies(workload, first_attempt_abort_rates, false);
    }

    /**
     * @brief Exports calculated overall latencies per category to CSV (latency_results.csv).
     * @param csv_filepath Output path of the latency CSV file.
     * @return True if export succeeded; false otherwise.
     */
    bool ExportLatenciesCsv(const std::string& csv_filepath) const {
        auto latencies = ComputeOverallLatencies();
        return SunstormLatencyCalculator::ExportLatenciesCsv(csv_filepath, workload.name, latencies);
    }


    void Run() {
        current_time_ = 0.0;
        converged_t_start_ = 0.0;
        converged_t_end_ = 0.0;
        saturated_t_start_ = 0.0;
        saturated_t_end_ = 0.0;
        status_ = SunstormSimulationStatus::NOT_CONVERGED;
        initial_txns_.clear();
        attempt1_finished_txn_ids_.clear();
        attempt_records_.clear();

        while (!events_.empty()) {
            events_.pop();
        }

        events_.push(SunstormEvent{0.0, SunstormEventType::TxnArrival, nullptr});
        events_.push(SunstormEvent{kAbortRateSaturationCheckIntervalMs, SunstormEventType::AbortRateSaturationCheck, nullptr});
        events_.push(SunstormEvent{1000.0 + kStabilityWindowMs, SunstormEventType::StabilityCheck, nullptr});

        while (!events_.empty() && status_ == SunstormSimulationStatus::NOT_CONVERGED) {
            SunstormEvent event = events_.top();
            events_.pop();

            if (event.timestamp > max_simulation_time_ms) {
                break;
            }

            current_time_ = event.timestamp;

            if (event.type != SunstormEventType::TxnArrival &&
                event.type != SunstormEventType::AbortRateSaturationCheck &&
                event.type != SunstormEventType::StabilityCheck) {
                if (!event.txn || event.txn->status == TxnStatus::ABORTED) {
                    continue;
                }
            }

            switch (event.type) {
                case SunstormEventType::TxnArrival: {
                    std::shared_ptr<Transaction> txn = event.txn;
                    if (!txn) {
                        txn = std::make_shared<Transaction>(workload.GetNextTxn(current_time_));
                        initial_txns_.push_back({txn->txn_id, txn->original_start_time_ms});

                        if (workload.kTxnPerSecond > 0.0) {
                            double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                            double next_arrival = current_time_ + inter_arrival_ms;
                            events_.push(SunstormEvent{next_arrival, SunstormEventType::TxnArrival, nullptr});
                        }
                    }

                    double half_read_time = workload.read_time_ms / 2.0;
                    events_.push(SunstormEvent{current_time_ + half_read_time, SunstormEventType::RequestRead_Local, txn});
                    break;
                }

                case SunstormEventType::RequestRead_Local: {
                    auto txn = event.txn;
                    cc.RequestRead_Local(txn, current_time_);

                    if (txn->status != TxnStatus::ABORTED) {
                        double delay = (workload.read_time_ms / 2.0) + workload.compute_time_ms;
                        events_.push(SunstormEvent{current_time_ + delay, SunstormEventType::RequestWrite_Local, txn});
                    }
                    break;
                }

                case SunstormEventType::RequestWrite_Local: {
                    auto txn = event.txn;
                    cc.RequestWrite_Local(txn, current_time_);

                    if (txn->status != TxnStatus::ABORTED) {
                        events_.push(SunstormEvent{current_time_ + 1.0, SunstormEventType::RequestCommit_Local, txn});
                    }
                    break;
                }

                case SunstormEventType::RequestCommit_Local: {
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestCommit_Local(txn);

                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status_known_to_region[txn->home_region_id] != TxnStatus::ABORTED) {
                        if (!txn->is_multi_region) {
                            cc.Commit(txn, current_time_);
                            txn->end_timestamp = current_time_ + workload.write_time_ms;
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
                            events_.push(SunstormEvent{t_remote_event, SunstormEventType::RequestCommit_Remote, txn});
                        }
                    }
                    break;
                }

                case SunstormEventType::RequestCommit_Remote: {
                    auto txn = event.txn;
                    auto aborted_txns_map = cc.RequestCommit_Remote(txn, current_time_);

                    ProcessAbortedTransactions(aborted_txns_map);

                    if (txn->status == TxnStatus::PREPARED) {
                        double t_commit_event = current_time_ + 0.5 * workload.kWRTTMs;
                        events_.push(SunstormEvent{t_commit_event, SunstormEventType::Commit, txn});
                    }
                    break;
                }

                case SunstormEventType::Abort: {
                    cc.Abort(event.txn);
                    break;
                }

                case SunstormEventType::Commit: {
                    auto txn = event.txn;
                    if (txn->status == TxnStatus::PREPARED) {
                        cc.Commit(txn, current_time_);
                        txn->end_timestamp = current_time_ + workload.write_time_ms;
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

                case SunstormEventType::AbortRateSaturationCheck: {
                    if (CheckAbortRateSaturation()) {
                        status_ = SunstormSimulationStatus::ABORT_SATURATED;
                        break;
                    }
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(SunstormEvent{next_check, SunstormEventType::AbortRateSaturationCheck, nullptr});
                    break;
                }

                case SunstormEventType::StabilityCheck: {
                    double conv_t_start = 0.0;
                    double conv_t_end = 0.0;
                    if (CheckConvergence(conv_t_start, conv_t_end)) {
                        status_ = SunstormSimulationStatus::CONVERGED;
                        converged_t_start_ = conv_t_start;
                        converged_t_end_ = conv_t_end;
                        break;
                    }
                    double next_check = current_time_ + kStabilityCheckIntervalMs;
                    events_.push(SunstormEvent{next_check, SunstormEventType::StabilityCheck, nullptr});
                    break;
                }
            }
        }
    }

private:
    mutable std::deque<std::pair<TxnId, double>> initial_txns_;
    mutable std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<SunstormEvent, std::vector<SunstormEvent>, std::greater<SunstormEvent>> events_;

    void ProcessAbortedTransactions(const SunstormAbortMap& aborted_txns_map) {
        for (const auto& [ab_id, entry] : aborted_txns_map) {
            const auto& ab = entry.txn;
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
                events_.push(SunstormEvent{current_time_ + 0.5 * workload.kWRTTMs, SunstormEventType::Abort, ab});
            }

            if (workload.restart_aborted_txns) {
                double retry_delay = aborted_at_home ? 1.0 : (0.5 * workload.kWRTTMs + 1.0);
                double retry_time = current_time_ + retry_delay;
                auto new_txn = Transaction::CreateRetryTxn(ab, retry_time);
                events_.push(SunstormEvent{retry_time, SunstormEventType::TxnArrival, new_txn});
            }
        }
    }
};

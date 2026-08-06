#pragma once

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <queue>
#include <vector>
#include "AdjudicatorSystem.h"
#include "DSQLTransaction.h"
#include "DSQLWorkload.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <utility>
#include <unordered_set>

enum class DSQLEventType {
    TxnArrival,
    PreCommitDecideDone,
    TxnRetryArrival,
    AbortRateSaturationCheck
};

struct DSQLEvent {
    double timestamp{0.0};
    DSQLEventType type{DSQLEventType::TxnArrival};
    std::shared_ptr<DSQLTransaction> txn{nullptr};
};

struct DSQLEventPriorityCompare {
    bool operator()(const DSQLEvent& a, const DSQLEvent& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

struct DSQLAttemptRecord {
    double start_time{0.0};
    double decision_time{0.0};
    size_t category_index{0};
    int attempt_count{1};
    bool is_aborted{false};
};

struct DSQLAttemptStat {
    size_t category_index{0};
    int attempt_count{1};
    uint64_t total_attempts{0};
    uint64_t aborted_attempts{0};
    double abort_rate{0.0};
};

enum class DSQLSimulationStatus {
    STABLE,
    ABORT_SATURATED
 };


inline std::string DSQLSimulationStatusToString(DSQLSimulationStatus status) {
    switch (status) {
        case DSQLSimulationStatus::ABORT_SATURATED:
            return "ABORT_SATURATED";
        case DSQLSimulationStatus::STABLE:
        default:
            return "STABLE";
    }
}


static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;


class DSQLSimulator {
public:
    const DSQLWorkload& workload;
    AdjudicatorSystem adjudicator;

    DSQLSimulator(const DSQLWorkload& wl)
        : workload(wl), adjudicator(wl) {}

    DSQLSimulationStatus GetStatus() const { return status_; }
    double GetCurrentTime() const { return current_time_; }

    const std::vector<std::shared_ptr<DSQLTransaction>>& GetTransactions() const {
        return transactions_;
    }

    double GetTimespanStart() const { return 1000.0; }

    double GetTimespanEnd() const {
        double latest_unfinished_start_time = -1.0;
        for (const auto& txn : initial_txns_) {
            if (attempt1_finished_txn_ids_.find(txn->txn_id) == attempt1_finished_txn_ids_.end()) {
                if (txn->original_start_time_ms > latest_unfinished_start_time) {
                    latest_unfinished_start_time = txn->original_start_time_ms;
                }
            }
        }

        if (latest_unfinished_start_time >= 0.0) {
            return latest_unfinished_start_time - 1.0;
        }
        return current_time_;
    }

    std::vector<DSQLAttemptStat> ComputeAttemptAbortRates() const {
        double t_start = GetTimespanStart();
        double t_end = GetTimespanEnd();

        // Map: (category_index, attempt_count) -> (total_attempts, aborted_attempts)
        std::map<std::pair<size_t, int>, std::pair<uint64_t, uint64_t>> stats;

        for (const auto& rec : attempt_records_) {
            if (rec.start_time >= t_start && rec.start_time <= t_end) {
                auto key = std::make_pair(rec.category_index, rec.attempt_count);
                stats[key].first += 1;
                if (rec.is_aborted) {
                    stats[key].second += 1;
                }
            }
        }

        std::vector<DSQLAttemptStat> result;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            int max_attempt = 1;
            for (const auto& [key, val] : stats) {
                if (key.first == c && key.second > max_attempt) {
                    max_attempt = key.second;
                }
            }

            for (int a = 1; a <= max_attempt; ++a) {
                auto key = std::make_pair(c, a);
                uint64_t total = 0;
                uint64_t aborted = 0;
                auto it = stats.find(key);
                if (it != stats.end()) {
                    total = it->second.first;
                    aborted = it->second.second;
                }
                double rate = (total > 0) ? (static_cast<double>(aborted) / static_cast<double>(total)) : 0.0;
                result.push_back(DSQLAttemptStat{c, a, total, aborted, rate});
            }
        }

        return result;
    }

    bool CheckAbortRateSaturation() const {
        if (current_time_ < kAbortRateSaturationIntervalMs) {
            return false;
        }


        double window_start = current_time_ - kAbortRateSaturationIntervalMs;
        size_t num_categories = workload.categories.size();
        std::vector<uint64_t> total_attempt_1(num_categories, 0);
        std::vector<uint64_t> aborted_attempt_1(num_categories, 0);


        for (const auto& rec : attempt_records_) {
            if (rec.attempt_count == 1 && rec.start_time >= window_start && rec.start_time <= current_time_) {
                if (rec.category_index < num_categories) {
                    total_attempt_1[rec.category_index]++;
                    if (rec.is_aborted) {
                        aborted_attempt_1[rec.category_index]++;
                    }
                }
            }
        }


        for (size_t c = 0; c < num_categories; ++c) {
            if (total_attempt_1[c] > 0) {
                double rate = static_cast<double>(aborted_attempt_1[c]) / static_cast<double>(total_attempt_1[c]);
                if (rate > 0.99) {
                    return true;
                }
            }
        }
        return false;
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


        file << workload.name << "," << DSQLSimulationStatusToString(status_) << "\n";


        file.close();
        return true;
    }


    void Run() {
        current_time_ = 0.0;
        transactions_.clear();
        initial_txns_.clear();
        attempt1_finished_txn_ids_.clear();
        attempt_records_.clear();

        while (!events_.empty()) {
            events_.pop();
        }

        // Schedule initial transaction arrival at t = 0.0
        events_.push(DSQLEvent{0.0, DSQLEventType::TxnArrival, nullptr});
        // Schedule periodic saturation check starting at kAbortRateSaturationCheckIntervalMs
        events_.push(DSQLEvent{kAbortRateSaturationCheckIntervalMs, DSQLEventType::AbortRateSaturationCheck, nullptr});


        while (!events_.empty() && status_ == DSQLSimulationStatus::STABLE) {
            DSQLEvent event = events_.top();
            events_.pop();

            current_time_ = event.timestamp;

            if (current_time_ > workload.min_simulation_duration_ms) {
                std::cout << "Finish: current time =" << current_time_ << ", min time = " << workload.min_simulation_duration_ms << std::endl;
                break;
            }

            switch (event.type) {
                case DSQLEventType::TxnArrival: {
                    auto txn = std::make_shared<DSQLTransaction>(workload.GetNextTxn(current_time_));
                    transactions_.push_back(txn);
                    initial_txns_.push_back(txn);

                    // Schedule next transaction arrival if within min_simulation_duration_ms
                    if (workload.kTxnPerSecond > 0.0) {
                        double inter_arrival_ms = 1000.0 / workload.kTxnPerSecond;
                        double next_arrival = current_time_ + inter_arrival_ms;
                        events_.push(DSQLEvent{next_arrival, DSQLEventType::TxnArrival, nullptr});
                    }

                    // Put transaction into execution state for pre_commit_decide_latency_ms
                    events_.push(DSQLEvent{
                        current_time_ + txn->category.pre_commit_decide_latency_ms,
                        DSQLEventType::PreCommitDecideDone,
                        txn
                    });
                    break;
                }

                case DSQLEventType::PreCommitDecideDone: {
                    auto txn = event.txn;
                    if (!txn) break;

                    bool success = adjudicator.AttemptCommit(*txn, current_time_);
                    if (success) {
                        txn->end_timestamp = current_time_ + txn->category.post_commit_latency_ms;
                        txn->is_aborted = false;
                    } else {
                        txn->is_aborted = true;
                        if (workload.restart_aborted_txns) {
                            double retry_time = current_time_ + txn->category.post_abort_latency_ms;
                            events_.push(DSQLEvent{
                                retry_time,
                                DSQLEventType::TxnRetryArrival,
                                txn
                            });
                        }
                    }

                    if (txn->attempt_count == 1) {
                        attempt1_finished_txn_ids_.insert(txn->txn_id);
                    }

                    attempt_records_.push_back(DSQLAttemptRecord{
                        txn->start_timestamp,
                        current_time_,
                        txn->category_index,
                        txn->attempt_count,
                        !success
                    });

                    break;
                }

                case DSQLEventType::TxnRetryArrival: {
                    auto ab = event.txn;
                    if (!ab) break;

                    // Reschedule transaction from the beginning
                    auto new_txn = std::make_shared<DSQLTransaction>(
                        ab->txn_id,
                        ab->category,
                        ab->read_keys,
                        ab->write_keys,
                        current_time_,
                        ab->category_index,
                        ab->original_start_time_ms
                    );
                    new_txn->attempt_count = ab->attempt_count + 1;

                    auto it = std::find(transactions_.begin(), transactions_.end(), ab);
                    if (it != transactions_.end()) {
                        *it = new_txn;
                    } else {
                        transactions_.push_back(new_txn);
                    }

                    events_.push(DSQLEvent{
                        current_time_ + new_txn->category.pre_commit_decide_latency_ms,
                        DSQLEventType::PreCommitDecideDone,
                        new_txn
                    });
                    break;
                }

                case DSQLEventType::AbortRateSaturationCheck: {
                    if (CheckAbortRateSaturation()) {
                        status_ = DSQLSimulationStatus::ABORT_SATURATED;
                        break;
                    }
                    events_.push(DSQLEvent{
                        current_time_ + kAbortRateSaturationCheckIntervalMs,
                        DSQLEventType::AbortRateSaturationCheck,
                        nullptr
                    });
                    break;
                }

            }
        }
    }

private:
    double current_time_{0.0};
    DSQLSimulationStatus status_{DSQLSimulationStatus::STABLE};
    std::vector<std::shared_ptr<DSQLTransaction>> transactions_;
    std::vector<std::shared_ptr<DSQLTransaction>> initial_txns_;
    std::unordered_set<DSQLTxnId> attempt1_finished_txn_ids_;
    std::priority_queue<DSQLEvent, std::vector<DSQLEvent>, DSQLEventPriorityCompare> events_;

    std::vector<DSQLAttemptRecord> attempt_records_;
};

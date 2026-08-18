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

struct DataPoint {
    double timestamp;
    double value;
};

inline std::vector<DataPoint> aggregate_into_time_buckets(const std::vector<DataPoint>& data, double bucket_size_ms = 100.0) {
    if (data.empty() || bucket_size_ms <= 0.0) {
        return {};
    }

    struct BucketStat {
        double sum_values{0.0};
        size_t count{0};
    };

    std::map<uint64_t, BucketStat> buckets;
    for (const auto& pt : data) {
        uint64_t b_idx = static_cast<uint64_t>(std::floor(pt.timestamp / bucket_size_ms));
        buckets[b_idx].sum_values += pt.value;
        buckets[b_idx].count++;
    }

    std::vector<DataPoint> aggregated;
    aggregated.reserve(buckets.size());
    for (const auto& [b_idx, stat] : buckets) {
        if (stat.count > 0) {
            double bucket_timestamp = (static_cast<double>(b_idx) + 0.5) * bucket_size_ms;
            double avg_value = stat.sum_values / static_cast<double>(stat.count);
            aggregated.push_back(DataPoint{bucket_timestamp, avg_value});
        }
    }

    return aggregated;
}

inline bool is_significantly_increasing_time_aware(const std::vector<DataPoint>& data, double alpha = 0.05) {
    size_t n = data.size();
    if (n < 3) return false;

    double sum_t = 0.0, sum_x = 0.0;
    for (const auto& pt : data) {
        sum_t += pt.timestamp;
        sum_x += pt.value;
    }
    double mean_t = sum_t / n;
    double mean_x = sum_x / n;

    double num = 0.0, den = 0.0;
    for (const auto& pt : data) {
        num += (pt.timestamp - mean_t) * (pt.value - mean_x);
        den += (pt.timestamp - mean_t) * (pt.timestamp - mean_t);
    }

    if (den == 0.0) return false;

    double beta1 = num / den;
    if (beta1 <= 0.0) return false;

    double rss = 0.0;
    for (const auto& pt : data) {
        double pred = mean_x + beta1 * (pt.timestamp - mean_t);
        double res = pt.value - pred;
        rss += res * res;
    }

    double df = static_cast<double>(n - 2);
    if (df <= 0.0) return false;
    double residual_variance = rss / df;
    double se_beta1 = std::sqrt(residual_variance / den);

    if (se_beta1 == 0.0) return true;

    double t_stat = beta1 / se_beta1;
    double t_critical = (df > 10.0 ? 1.73 : 2.0);

    return t_stat >= t_critical;
}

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

struct SSIAttemptRecord {
    double start_time{0.0};
    double decision_time{0.0};
    size_t category_index{0};
    int attempt_count{1};
    bool is_aborted{false};
};

struct SSIAttemptStat {
    size_t category_index{0};
    int attempt_count{1};
    uint64_t total_attempts{0};
    uint64_t aborted_attempts{0};
    double abort_rate{0.0};
};

enum class SSISimulationStatus {
    NOT_CONVERGED,
    CONVERGED,
    ABORT_SATURATED
};

inline std::string SSISimulationStatusToString(SSISimulationStatus status) {
    switch (status) {
        case SSISimulationStatus::CONVERGED:
            return "CONVERGED";
        case SSISimulationStatus::ABORT_SATURATED:
            return "ABORT_SATURATED";
        case SSISimulationStatus::NOT_CONVERGED:
        default:
            return "NOT_CONVERGED";
    }
}

static constexpr double kBucketSizeMs = 100.0;
static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;
static constexpr double kStabilityWindowMs = 5000.0;
static constexpr double kStabilityCheckIntervalMs = 1000.0;
static constexpr double kMaxSimulationTimeMs = 80000.0;
static constexpr size_t kMinTxnsPerCategoryInStabilityWindow = 5;
static constexpr size_t kMinTxnsPerCategoryInSaturationWindow = 25;

class SSISimulator {
public:
    const Workload& workload;
    SSIManager ssi_manager;
    const double max_simulation_time_ms;

    SSISimulator(const Workload& wl)
        : workload(wl), ssi_manager(wl.db),
          max_simulation_time_ms((wl.kTxnPerSecond > 0.0) ? std::max((1000.0 / wl.kTxnPerSecond) * 1000.0, kMaxSimulationTimeMs) : kMaxSimulationTimeMs) {}

    SSISimulationStatus GetStatus() const { return status_; }
    double GetCurrentTime() const { return current_time_; }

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

    double GetTimespanStart() const {
        if (status_ == SSISimulationStatus::CONVERGED && converged_t_start_ > 0.0) {
            return converged_t_start_;
        }
        if (status_ == SSISimulationStatus::ABORT_SATURATED && saturated_t_start_ > 0.0) {
            return saturated_t_start_;
        }
        return 1000.0;
    }

    double GetTimespanEnd() const {
        if (status_ == SSISimulationStatus::CONVERGED && converged_t_end_ > 0.0) {
            return converged_t_end_;
        }
        if (status_ == SSISimulationStatus::ABORT_SATURATED && saturated_t_end_ > 0.0) {
            return saturated_t_end_;
        }
        return GetUnfinishedAttempt1TimespanEnd();
    }

    std::vector<SSIAttemptStat> ComputeAttemptAbortRates() const {
        double t_start = GetTimespanStart();
        double t_end = GetTimespanEnd();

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

        std::vector<SSIAttemptStat> result;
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
                result.push_back(SSIAttemptStat{c, a, total, aborted, rate});
            }
        }

        return result;
    }

    bool CheckAbortRateSaturation() const {
        double window_end = GetUnfinishedAttempt1TimespanEnd();
        if (window_end < kAbortRateSaturationIntervalMs) {
            return false;
        }

        double default_window_start = window_end - kAbortRateSaturationIntervalMs;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> all_cat_attempt1;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1 && rec.start_time <= window_end) {
                    all_cat_attempt1.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            if (all_cat_attempt1.size() < kMinTxnsPerCategoryInSaturationWindow) {
                continue;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (const auto& pt : all_cat_attempt1) {
                if (pt.timestamp >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < kMinTxnsPerCategoryInSaturationWindow) {
                size_t target_idx = all_cat_attempt1.size() - kMinTxnsPerCategoryInSaturationWindow;
                cat_window_start = all_cat_attempt1[target_idx].timestamp;
            }

            uint64_t total = 0;
            uint64_t aborted = 0;
            for (const auto& pt : all_cat_attempt1) {
                if (pt.timestamp >= cat_window_start) {
                    total++;
                    if (pt.value == 1.0) {
                        aborted++;
                    }
                }
            }

            if (total >= kMinTxnsPerCategoryInSaturationWindow) {
                double rate = static_cast<double>(aborted) / static_cast<double>(total);
                if (rate > 0.99) {
                    saturated_t_start_ = cat_window_start;
                    saturated_t_end_ = window_end;
                    return true;
                }
            }
        }
        return false;
    }

    bool CheckConvergence(double& out_converged_t_start, double& out_converged_t_end) const {
        double t_end_candidate = GetUnfinishedAttempt1TimespanEnd();
        if (t_end_candidate < 1000.0 + kStabilityWindowMs) {
            return false;
        }

        double default_window_start = t_end_candidate - kStabilityWindowMs;
        double min_cat_window_start = default_window_start;
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> all_cat_attempt1_datapoints;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1 && rec.start_time <= t_end_candidate) {
                    all_cat_attempt1_datapoints.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            if (all_cat_attempt1_datapoints.size() < kMinTxnsPerCategoryInStabilityWindow) {
                return false;
            }

            double cat_window_start = default_window_start;
            size_t count_in_default_window = 0;
            for (const auto& pt : all_cat_attempt1_datapoints) {
                if (pt.timestamp >= default_window_start) {
                    count_in_default_window++;
                }
            }

            if (count_in_default_window < kMinTxnsPerCategoryInStabilityWindow) {
                size_t target_idx = all_cat_attempt1_datapoints.size() - kMinTxnsPerCategoryInStabilityWindow;
                cat_window_start = all_cat_attempt1_datapoints[target_idx].timestamp;
            }

            if (cat_window_start < min_cat_window_start) {
                min_cat_window_start = cat_window_start;
            }

            std::vector<DataPoint> cat_datapoints;
            for (const auto& pt : all_cat_attempt1_datapoints) {
                if (pt.timestamp >= cat_window_start) {
                    cat_datapoints.push_back(pt);
                }
            }

            auto bucketed = aggregate_into_time_buckets(cat_datapoints, kBucketSizeMs);
            if (is_significantly_increasing_time_aware(bucketed)) {
                return false;
            }
        }

        out_converged_t_start = min_cat_window_start;
        out_converged_t_end = t_end_candidate;
        return true;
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

    bool ExportCsvForPlotting(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open plot CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "category_index,bucket_timestamp_ms,avg_latency_ms,abort_rate,t_start_ms,t_end_ms\n";

        double t_start = GetTimespanStart();
        double t_end = GetTimespanEnd();
        size_t num_categories = workload.categories.size();

        for (size_t c = 0; c < num_categories; ++c) {
            std::vector<DataPoint> cat_datapoints;
            for (const auto& rec : attempt_records_) {
                if (rec.category_index == c && rec.attempt_count == 1) {
                    cat_datapoints.push_back(DataPoint{rec.start_time, rec.is_aborted ? 1.0 : 0.0});
                }
            }

            auto bucketed = aggregate_into_time_buckets(cat_datapoints, kBucketSizeMs);
            for (const auto& pt : bucketed) {
                file << c << ","
                     << pt.timestamp << ","
                     << 0.0 << ","
                     << pt.value << ","
                     << t_start << ","
                     << t_end << "\n";
            }
        }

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

                        attempt_records_.push_back(SSIAttemptRecord{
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
    double current_time_{0.0};
    double converged_t_start_{0.0};
    double converged_t_end_{0.0};
    mutable double saturated_t_start_{0.0};
    mutable double saturated_t_end_{0.0};
    SSISimulationStatus status_{SSISimulationStatus::NOT_CONVERGED};
    mutable std::deque<std::pair<TxnId, double>> initial_txns_;
    mutable std::unordered_set<TxnId> attempt1_finished_txn_ids_;
    std::priority_queue<SSIEvent, std::vector<SSIEvent>, SSIEventPriorityCompare> events_;
    std::vector<SSIAttemptRecord> attempt_records_;

    void ScheduleRetry(const std::shared_ptr<Transaction>& txn) {
        txn->in_RW_conflicts.clear();
        ssi_manager.releaseLocks(txn);
        if (txn->attempt_count == 1) {
            attempt1_finished_txn_ids_.insert(txn->txn_id);
        }

        attempt_records_.push_back(SSIAttemptRecord{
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

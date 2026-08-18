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
#include "DSQLLatencyCalculator.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <utility>
#include <unordered_set>
#include <cmath>

/**
 * @brief Represents a generic timestamped metric value (e.g. transaction abort status).
 */
struct DataPoint {
    double timestamp; // transaction start_timestamp (ms)
    double value;     // metric value (1.0 for abort, 0.0 for commit)
};

/**
 * @brief Aggregates timestamped data points into fixed-size time buckets and computes the mean value per bucket.
 * @param data Vector of timestamped DataPoint elements.
 * @param bucket_size_ms Duration of each time bucket in milliseconds (default: 100.0 ms).
 * @return Vector of aggregated DataPoint elements representing bucket midpoints and mean values.
 */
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

/**
 * @brief Evaluates whether a set of bucketed data points displays a statistically significant positive linear slope.
 * @param data Vector of bucketed DataPoint elements.
 * @param alpha Significance level for the one-tailed hypothesis test (default: 0.05).
 * @return True if slope is positive and t-statistic exceeds critical value; false otherwise.
 */
inline bool is_significantly_increasing_time_aware(const std::vector<DataPoint>& data, double alpha = 0.05) {
    size_t n = data.size();
    if (n < 3) return false;

    // 1. Calculate means
    double sum_t = 0.0, sum_x = 0.0;
    for (const auto& pt : data) {
        sum_t += pt.timestamp;
        sum_x += pt.value;
    }
    double mean_t = sum_t / n;
    double mean_x = sum_x / n;

    // 2. Compute slope (beta1) and intercept (beta0)
    double num = 0.0, den = 0.0;
    for (const auto& pt : data) {
        num += (pt.timestamp - mean_t) * (pt.value - mean_x);
        den += (pt.timestamp - mean_t) * (pt.timestamp - mean_t);
    }

    if (den == 0.0) return false; // Avoid division by zero if all timestamps are identical

    double beta1 = num / den;

    // If slope is flat or negative, it's not increasing
    if (beta1 <= 0.0) return false;

    // 3. Compute Residual Standard Error
    double rss = 0.0; // Residual sum of squares
    for (const auto& pt : data) {
        double pred = mean_x + beta1 * (pt.timestamp - mean_t);
        double res = pt.value - pred;
        rss += res * res;
    }

    double df = static_cast<double>(n - 2); // Degrees of freedom
    if (df <= 0.0) return false;
    double residual_variance = rss / df;
    double se_beta1 = std::sqrt(residual_variance / den); // Standard Error of Slope

    if (se_beta1 == 0.0) return true; // Perfect line fit with positive slope

    // 4. Compute t-statistic
    double t_stat = beta1 / se_beta1;

    // Critical value approximation for one-tailed test at alpha = 0.05
    double t_critical = (df > 10.0 ? 1.73 : 2.0);

    return t_stat >= t_critical;
}

/**
 * @brief Discrete-event types processed in the DSQL simulation event loop.
 */
enum class DSQLEventType {
    TxnArrival,                 ///< New transaction arrival
    PreCommitDecideDone,        ///< 2PC pre-commit decision completed
    TxnRetryArrival,            ///< Retried transaction arrival after abort delay
    AbortRateSaturationCheck,   ///< Periodic saturation check (every 500ms)
    StabilityCheck              ///< Periodic stability and trend convergence check (every 1000ms)
};

/**
 * @brief Represents a single discrete event scheduled in the simulator's priority queue.
 */
struct DSQLEvent {
    double timestamp{0.0};
    DSQLEventType type{DSQLEventType::TxnArrival};
    std::shared_ptr<DSQLTransaction> txn{nullptr};
};

/**
 * @brief Min-heap comparator for DSQLEvent ordering by ascending timestamp.
 */
struct DSQLEventPriorityCompare {
    bool operator()(const DSQLEvent& a, const DSQLEvent& b) const {
        return a.timestamp > b.timestamp; // min-heap by event timestamp
    }
};

/**
 * @brief Tracks execution details of a single transaction attempt.
 */
struct DSQLAttemptRecord {
    double start_time{0.0};
    double decision_time{0.0};
    size_t category_index{0};
    int attempt_count{1};
    bool is_aborted{false};
};

/**
 * @brief Summarizes attempt-level statistics for a transaction category.
 */
struct DSQLAttemptStat {
    size_t category_index{0};
    int attempt_count{1};
    uint64_t total_attempts{0};
    uint64_t aborted_attempts{0};
    double abort_rate{0.0};
};

/**
 * @brief Final status outcome of a workload simulation run.
 */
enum class DSQLSimulationStatus {
    NOT_CONVERGED,   ///< Simulation completed maximum duration without converging or saturating
    CONVERGED,       ///< Abort rates stabilized with no increasing trend over the stability window
    ABORT_SATURATED  ///< 1st-attempt abort rate exceeded threshold (>0.99) for a category
 };

/**
 * @brief Converts DSQLSimulationStatus enum value to string representation.
 */
inline std::string DSQLSimulationStatusToString(DSQLSimulationStatus status) {
    switch (status) {
        case DSQLSimulationStatus::CONVERGED:
            return "CONVERGED";
        case DSQLSimulationStatus::ABORT_SATURATED:
            return "ABORT_SATURATED";
        case DSQLSimulationStatus::NOT_CONVERGED:
        default:
            return "NOT_CONVERGED";
    }
}

static constexpr double kBucketSizeMs = 100.0;
static constexpr double kAbortRateSaturationIntervalMs = 1000.0;
static constexpr double kAbortRateSaturationCheckIntervalMs = 500.0;
static constexpr double kStabilityWindowMs = 5000.0;
static constexpr double kStabilityCheckIntervalMs = 1000.0;
static constexpr double kMaxSimulationTimeMs = 50000.0;
static constexpr size_t kMinTxnsPerCategoryInStabilityWindow = 5;
static constexpr size_t kMinTxnsPerCategoryInSaturationWindow = 25;

/**
 * @brief Main discrete-event simulator for DSQL (Distributed SQL 2PC).
 */
class DSQLSimulator {
public:
    const DSQLWorkload& workload;
    AdjudicatorSystem adjudicator;
    const double max_simulation_time_ms;

    DSQLSimulator(const DSQLWorkload& wl)
        : workload(wl), adjudicator(wl),
          max_simulation_time_ms((wl.kTxnPerSecond > 0.0) ? std::max((1000.0 / wl.kTxnPerSecond) * 1000.0, 50000.0) : 50000.0) {}

    DSQLSimulationStatus GetStatus() const { return status_; }
    double GetCurrentTime() const { return current_time_; }

    const std::vector<std::shared_ptr<DSQLTransaction>>& GetTransactions() const {
        return transactions_;
    }

    /**
     * @brief Computes the latest start time of any initial transaction that has not completed attempt 1 yet.
     * @return T_end timestamp (1ms before latest unfinished initial attempt start, or current_time_ if all completed).
     */
    double GetUnfinishedAttempt1TimespanEnd() const {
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

    /**
     * @brief Gets the start timestamp of the evaluation timespan window.
     */
    double GetTimespanStart() const {
        if (status_ == DSQLSimulationStatus::CONVERGED && converged_t_start_ > 0.0) {
            return converged_t_start_;
        }
        if (status_ == DSQLSimulationStatus::ABORT_SATURATED && saturated_t_start_ > 0.0) {
            return saturated_t_start_;
        }
        return 1000.0;
    }

    /**
     * @brief Gets the end timestamp of the evaluation timespan window.
     */
    double GetTimespanEnd() const {
        if (status_ == DSQLSimulationStatus::CONVERGED && converged_t_end_ > 0.0) {
            return converged_t_end_;
        }
        if (status_ == DSQLSimulationStatus::ABORT_SATURATED && saturated_t_end_ > 0.0) {
            return saturated_t_end_;
        }
        return GetUnfinishedAttempt1TimespanEnd();
    }

    /**
     * @brief Computes attempt-level abort rates for each transaction category within the steady-state window.
     * @return Vector of DSQLAttemptStat containing total attempts, aborted attempts, and abort rates.
     */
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

    /**
     * @brief Checks if any transaction category has a 1st-attempt abort rate > 0.99 over at least kMinTxnsPerCategoryInSaturationWindow transactions ending at GetUnfinishedAttempt1TimespanEnd().
     * @return True if abort rate saturation is detected; false otherwise.
     */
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

            // Never declare saturation if there are not at least 25 transactions total for this category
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

    /**
     * @brief Checks if all transaction categories show no significantly increasing trend in 1st-attempt abort rates.
     * @param out_converged_t_start Output parameter set to the minimum stability window start timestamp upon convergence.
     * @param out_converged_t_end Output parameter set to the T_end candidate timestamp upon convergence.
     * @return True if stability convergence criteria are satisfied; false otherwise.
     */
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

        file << workload.name << "," << DSQLSimulationStatusToString(status_) << "\n";

        file.close();
        return true;
    }

    /**
     * @brief Computes overall latency distributions for each transaction category using DSQLLatencyCalculator.
     * @return Vector of DSQLOverallLatencyResult.
     */
    std::vector<DSQLOverallLatencyResult> ComputeOverallLatencies() const {
        if (status_ == DSQLSimulationStatus::ABORT_SATURATED) {
            std::vector<double> abort_rates(workload.categories.size(), 1.0);
            return DSQLLatencyCalculator::CalculateWorkloadLatencies(workload, abort_rates, true);
        }

        std::vector<double> first_attempt_abort_rates(workload.categories.size(), 0.0);
        auto stats = ComputeAttemptAbortRates();
        for (const auto& stat : stats) {
            if (stat.attempt_count == 1 && stat.category_index < first_attempt_abort_rates.size()) {
                first_attempt_abort_rates[stat.category_index] = stat.abort_rate;
            }
        }

        return DSQLLatencyCalculator::CalculateWorkloadLatencies(workload, first_attempt_abort_rates, false);
    }

    /**
     * @brief Exports calculated overall latencies per category to CSV (latency_results.csv).
     * @param csv_filepath Output path of the latency CSV file.
     * @return True if export succeeded; false otherwise.
     */
    bool ExportLatenciesCsv(const std::string& csv_filepath) const {
        auto latencies = ComputeOverallLatencies();
        return DSQLLatencyCalculator::ExportLatenciesCsv(csv_filepath, workload.name, latencies);
    }

    /**
     * @brief Exports 100ms bucketized abort rates and timespan markers to CSV (*_plot_data.csv) for Python plotting.
     * @param csv_filepath Output path of the plotting CSV file.
     * @return True if export succeeded; false otherwise.
     */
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

    /**
     * @brief Runs the main discrete-event simulation until convergence, abort saturation, max time, or queue depletion.
     */
    void Run() {
        current_time_ = 0.0;
        converged_t_start_ = 0.0;
        converged_t_end_ = 0.0;
        saturated_t_start_ = 0.0;
        saturated_t_end_ = 0.0;
        status_ = DSQLSimulationStatus::NOT_CONVERGED;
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
        // Schedule periodic stability check starting at 1000.0 + kStabilityWindowMs
        events_.push(DSQLEvent{1000.0 + kStabilityWindowMs, DSQLEventType::StabilityCheck, nullptr});

        while (!events_.empty() && status_ == DSQLSimulationStatus::NOT_CONVERGED) {
            DSQLEvent event = events_.top();
            events_.pop();

            if (event.timestamp > max_simulation_time_ms) {
                break;
            }

            current_time_ = event.timestamp;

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
                    double next_check = current_time_ + kAbortRateSaturationCheckIntervalMs;
                    events_.push(DSQLEvent{
                        next_check,
                        DSQLEventType::AbortRateSaturationCheck,
                        nullptr
                    });
                    break;
                }

                case DSQLEventType::StabilityCheck: {
                    double conv_t_start = 0.0;
                    double conv_t_end = 0.0;
                    if (CheckConvergence(conv_t_start, conv_t_end)) {
                        status_ = DSQLSimulationStatus::CONVERGED;
                        converged_t_start_ = conv_t_start;
                        converged_t_end_ = conv_t_end;
                        break;
                    }
                    double next_check = current_time_ + kStabilityCheckIntervalMs;
                    events_.push(DSQLEvent{
                        next_check,
                        DSQLEventType::StabilityCheck,
                        nullptr
                    });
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
    DSQLSimulationStatus status_{DSQLSimulationStatus::NOT_CONVERGED};
    std::vector<std::shared_ptr<DSQLTransaction>> transactions_;
    std::vector<std::shared_ptr<DSQLTransaction>> initial_txns_;
    std::unordered_set<DSQLTxnId> attempt1_finished_txn_ids_;
    std::priority_queue<DSQLEvent, std::vector<DSQLEvent>, DSQLEventPriorityCompare> events_;

    std::vector<DSQLAttemptRecord> attempt_records_;
};

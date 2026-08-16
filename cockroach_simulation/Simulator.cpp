#include "Simulator.h"
#include <iostream>
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <ctime>
#include <stdexcept>

Simulator::Simulator() : workload_("", 0.0, {}, Database(0, {}), {{0.0, 1.0}}), cc_(workload_.seed) {}

Simulator::Simulator(Workload workload)
    : workload_(std::move(workload)), cc_(workload_.seed) {
    if (workload_.kTxnPerSecond > 0.0) {
        stability_interval_ms = std::max((100.0 / workload_.kTxnPerSecond) * 1000.0, 5000.0);
    }
    check_interim_time_ms = stability_interval_ms / 5.0;
    check_abort_rate_saturation_ms = stability_interval_ms / 5.0;

    double min_weight = 1.0;
    for (const auto& cat_pair : workload_.categories) {
        if (cat_pair.second > 0.0 && cat_pair.second < min_weight) {
            min_weight = cat_pair.second;
        }
    }

    if (workload_.kTxnPerSecond > 0.0 && min_weight > 0.0) {
        double req_cutoff = (kMinTxnsPerCategoryInStabilityWindow * 3.0) / (min_weight * workload_.kTxnPerSecond) * 1000.0;
        max_simulation_time_cutoff_ms = std::max(kDefaultMaxSimulationTimeCutoffMs, req_cutoff);
    }

    if (workload_.kTxnPerSecond > 0.0) {
        size_t est_txns = static_cast<size_t>(workload_.kTxnPerSecond * (max_simulation_time_cutoff_ms / 1000.0) * 1.2);
        transactions_.reserve(est_txns);
    }
}

double Simulator::GetReadRefreshLatency(const TxnPtr& txn, bool is_for_write) const {
    if (!txn) {
        throw std::invalid_argument("GetReadRefreshLatency called with nullptr transaction");
    }
    if (!txn->category.is_read_local || (is_for_write && !txn->category.is_write_local)) {
        return workload_.wrtt_ms;
    }
    return workload_.in_region_read_time_ms;
}

void Simulator::ScheduleEvent(double timestamp_ms, EventType type, const TxnPtr& txn, double target_timestamp, const Key& key, uint32_t read_refresh_for_write_count) {
    Event evt;
    evt.timestamp_ms = timestamp_ms;
    if (type == EventType::REQUEST_WRITE_INTENT) {
        std::uniform_real_distribution<double> dist_delay(0.0, 4.0);
        evt.timestamp_ms += dist_delay(rng_);
    }
    std::uniform_int_distribution<uint64_t> dist;
    evt.random_priority = dist(rng_);
    evt.event_id = next_event_id_++;
    evt.type = type;
    evt.txn = txn;
    evt.target_timestamp = target_timestamp;
    evt.key = key;
    evt.read_refresh_for_write_count = read_refresh_for_write_count;
    event_queue_.push(evt);
}

void Simulator::HandleStatusChange(const TxnStatusChange& change, double event_time_ms) {
    if (!change.txn || change.txn->GetStatus() == TxnStatus::ABORTED) return;

    if (change.status == TxnEventStatus::READ_SUCCESS) {
        if (change.txn->write_keys.empty()) {
            // Read-Only Transaction completes and commits after in_region_compute_time_ms!
            change.txn->SetStatus(TxnStatus::COMMITTED);
            double compute_delay = workload_.in_region_compute_time_ms;
            change.txn->end_timestamp = event_time_ms + compute_delay;
            change.txn->is_aborted = false;
            auto resolved_changes = cc_.OnTxnFinalized(change.txn);
            for (const auto& res_change : resolved_changes) {
                HandleStatusChange(res_change, event_time_ms);
            }
            return;
        }

        // Read-Write Transaction transitions to Write Phase
        change.txn->completed_write_keys_count = 0;

        double marked_delay = change.txn->category.read_timestamp_marked;

        bool is_multi_region_write = (change.txn->write_regions.size() > 1);

        for (const auto& key : change.txn->write_keys) {
            double arrival_delay = marked_delay;
            // Home region write intent arrives 0.5 WRTT earlier than remote regions for multi-region transactions
            if (is_multi_region_write && key.region == change.txn->home_region_id) {
                arrival_delay = std::max(0.0, marked_delay - 0.5 * workload_.wrtt_ms);
            }
            ScheduleEvent(event_time_ms + arrival_delay,
                          EventType::REQUEST_WRITE_INTENT,
                          change.txn,
                          0.0,
                          key,
                          change.txn->read_refresh_for_write_count);
        }
    } else if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ) {
        double refresh_delay = GetReadRefreshLatency(change.txn, /*is_for_write=*/false);
        ScheduleEvent(event_time_ms + refresh_delay,
                      EventType::REQUEST_READ_REFRESH_READ,
                      change.txn,
                      change.new_pushed_timestamp);
    } else if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_WRITE) {
        double refresh_delay = GetReadRefreshLatency(change.txn, /*is_for_write=*/true);
        ScheduleEvent(event_time_ms + refresh_delay,
                      EventType::REQUEST_READ_REFRESH_WRITE,
                      change.txn,
                      change.new_pushed_timestamp);
    } else if (change.status == TxnEventStatus::WRITE_SUCCESS_ON_KEY) {
        change.txn->completed_write_keys_count++;
        if (change.txn->IsWritePhaseComplete()) {
            double write_stored_delay = change.txn->category.write_intent_stored;
            ScheduleEvent(event_time_ms + write_stored_delay,
                          EventType::REQUEST_COMMIT,
                          change.txn);
        }
    } else if (change.status == TxnEventStatus::ABORTED) {
        AbortTransaction(change.txn, event_time_ms);
    }
}

void Simulator::AbortTransaction(const TxnPtr& txn, double event_time_ms) {
    if (!txn || txn->end_timestamp.has_value()) return;

    total_aborts_count_++;

    txn->SetStatus(TxnStatus::ABORTED);
    txn->end_timestamp = event_time_ms;
    txn->is_aborted = true;

    auto resolved_changes = cc_.RemoveTxnWriteIntents(txn);
    for (const auto& res_change : resolved_changes) {
        HandleStatusChange(res_change, event_time_ms);
    }

    if (workload_.restart_aborted_txns) {
        double retry_clock_error = workload_.SampleClockError();
        auto retry_txn = std::make_shared<Transaction>(
            txn->CreateRetryTxn(event_time_ms, workload_.max_clock_offset_ms, retry_clock_error)
        );
        if (txn->txn_id >= transactions_.size() || transactions_[txn->txn_id] != txn) {
            throw std::runtime_error("Transaction ID index mismatch in AbortTransaction for txn_id " + std::to_string(txn->txn_id));
        }
        transactions_[txn->txn_id] = retry_txn;

        double p1_latency = retry_txn->category.no_contention_phase_1;
        ScheduleEvent(event_time_ms + p1_latency, EventType::REQUEST_READ, retry_txn);
    }
}

bool Simulator::Step() {
    if (event_queue_.empty()) {
        return false;
    }

    Event evt = event_queue_.top();
    event_queue_.pop();

    current_time_ms_ = evt.timestamp_ms;
    const TxnPtr& txn = evt.txn;

    if (txn && txn->GetStatus() == TxnStatus::ABORTED) {
        return true;
    }

    switch (evt.type) {
        case EventType::TXN_DISPATCH: {
            if (workload_.kTxnPerSecond > 0.0 && !workload_.categories.empty()) {
                auto new_txn = std::make_shared<Transaction>(workload_.GetNextTxn(current_time_ms_));
                transactions_.push_back(new_txn);

                double p1_latency = new_txn->category.no_contention_phase_1;
                ScheduleEvent(current_time_ms_ + p1_latency, EventType::REQUEST_READ, new_txn);

                double inter_arrival_ms = 1000.0 / workload_.kTxnPerSecond;
                double next_arrival_time = current_time_ms_ + inter_arrival_ms;
                ScheduleEvent(next_arrival_time, EventType::TXN_DISPATCH, nullptr);
            }
            break;
        }

        case EventType::REQUEST_READ: {
            auto res = cc_.RequestRead(txn);
            if (res.has_value()) {
                HandleStatusChange(*res, current_time_ms_);
            }
            break;
        }

        case EventType::REQUEST_READ_REFRESH_READ: {
            bool refresh_ok = cc_.VerifyReadRefreshSuccessful(txn, evt.target_timestamp);

            if (refresh_ok) {
                txn->commit_timestamp = evt.target_timestamp;

                // Re-evaluate RequestRead at new timestamp
                auto reeval_res = cc_.RequestRead(txn);
                if (reeval_res.has_value()) {
                    if (reeval_res->status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ) {
                        // CockroachDB rule: A second timestamp push during read phase triggers an ABORT!
                        AbortTransaction(txn, current_time_ms_);
                    } else {
                        HandleStatusChange(*reeval_res, current_time_ms_);
                    }
                }
            } else {
                // Read refresh failed due to overwrite
                AbortTransaction(txn, current_time_ms_);
            }
            break;
        }

        case EventType::REQUEST_WRITE_INTENT: {
            if (evt.read_refresh_for_write_count != txn->read_refresh_for_write_count) {
                // Outdated write request from an earlier epoch invalidated by a read refresh for write
                break;
            }
            auto write_changes = cc_.RequestWrite(txn, evt.key);
            for (const auto& change : write_changes) {
                HandleStatusChange(change, current_time_ms_);
            }
            break;
        }

        case EventType::REQUEST_READ_REFRESH_WRITE: {
            txn->read_refresh_for_write_count++;
            bool refresh_ok = cc_.VerifyReadRefreshSuccessful(txn, evt.target_timestamp);

            if (refresh_ok) {

                // Remove old write intents placed at old commit_timestamp and unblock dependents
                auto old_intent_changes = cc_.RemoveTxnWriteIntents(txn);
                for (const auto& res_change : old_intent_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }

                txn->commit_timestamp = evt.target_timestamp;
                txn->completed_write_keys_count = 0;

                for (const auto& key : txn->write_keys) {
                    auto write_changes = cc_.RequestWrite(txn, key);
                    for (const auto& change : write_changes) {
                        if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_WRITE) {
                            AbortTransaction(txn, current_time_ms_);
                            break;
                        }
                        HandleStatusChange(change, current_time_ms_);
                    }
                    if (txn->GetStatus() == TxnStatus::ABORTED) break;
                }
            } else {
                AbortTransaction(txn, current_time_ms_);
            }
            break;
        }

        case EventType::REQUEST_COMMIT: {
            double commit_delay = txn->category.no_contention_phase_2;
            txn->end_timestamp = current_time_ms_ + commit_delay;
            txn->is_aborted = false;
            txn->SetStatus(TxnStatus::STAGING);

            double async_resolve_delay = (!txn->category.is_write_local) ? (0.5 * workload_.wrtt_ms) : 0.0;
            if (async_resolve_delay > 0.0) {
                ScheduleEvent(current_time_ms_ + async_resolve_delay,
                              EventType::ASYNC_COMMIT_RESOLVE,
                              txn);
            } else {
                txn->SetStatus(TxnStatus::COMMITTED);
                auto resolved_changes = cc_.OnTxnFinalized(txn);
                for (const auto& res_change : resolved_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }
            }
            break;
        }

        case EventType::ASYNC_COMMIT_RESOLVE: {
            txn->SetStatus(TxnStatus::COMMITTED);
            auto resolved_changes = cc_.OnTxnFinalized(txn);
            for (const auto& res_change : resolved_changes) {
                HandleStatusChange(res_change, current_time_ms_);
            }
            break;
        }

        case EventType::TXN_ABORT: {
            AbortTransaction(txn, current_time_ms_);
            break;
        }
    }

    CheckAndRunMVCCGarbageCollection();
    return true;
}

double Simulator::GetLowestActiveTxnTimestamp() const {
    double lowest_ts = current_time_ms_;
    for (const auto& txn : transactions_) {
        if (txn && (txn->GetStatus() == TxnStatus::ACTIVE || txn->GetStatus() == TxnStatus::STAGING)) {
            lowest_ts = std::min(lowest_ts, txn->commit_timestamp);
        }
    }
    return lowest_ts;
}

void Simulator::CheckAndRunMVCCGarbageCollection() {
    if (current_time_ms_ - last_mvcc_gc_watermark_ts_ >= kMvccGcWatermarkIntervalMs) {
        double lowest_active_ts = GetLowestActiveTxnTimestamp();
        cc_.GarbageCollectMVCC(lowest_active_ts);
        last_mvcc_gc_watermark_ts_ = current_time_ms_;
    }
}

double Simulator::GetTCompletedUpTo() const {
    double earliest_in_flight = current_time_ms_;
    for (const auto& txn : transactions_) {
        if (!txn->end_timestamp.has_value()) {
            if (txn->original_start_timestamp < earliest_in_flight) {
                earliest_in_flight = txn->original_start_timestamp;
            }
        }
    }
    return earliest_in_flight;
}

double Simulator::GetTResolvedUpTo() const {
    double earliest_unresolved = current_time_ms_;
    for (const auto& txn : transactions_) {
        if (txn->attempt_count == 1 && txn->GetStatus() != TxnStatus::ABORTED && !txn->end_timestamp.has_value()) {
            if (txn->original_start_timestamp < earliest_unresolved) {
                earliest_unresolved = txn->original_start_timestamp;
            }
        }
    }
    return earliest_unresolved;
}

bool Simulator::CheckAbortRateSaturation(double default_window_start, double window_end) const {
    size_t num_cats = workload_.categories.size();
    if (num_cats == 0) return false;

    for (size_t c = 0; c < num_cats; ++c) {
        std::vector<double> all_cat_attempt1_starts;
        std::vector<bool> all_cat_attempt1_aborted;

        for (const auto& txn : transactions_) {
            if (txn->category_index == c && txn->original_start_timestamp <= window_end) {
                all_cat_attempt1_starts.push_back(txn->original_start_timestamp);
                all_cat_attempt1_aborted.push_back(txn->GetStatus() == TxnStatus::ABORTED || txn->attempt_count > 1);
            }
        }

        if (all_cat_attempt1_starts.size() < kMinTxnsPerCategoryInSaturationWindow) {
            continue;
        }

        double cat_window_start = default_window_start;
        size_t count_in_default_window = 0;
        for (double ts : all_cat_attempt1_starts) {
            if (ts >= default_window_start) {
                count_in_default_window++;
            }
        }

        if (count_in_default_window < kMinTxnsPerCategoryInSaturationWindow) {
            size_t target_idx = all_cat_attempt1_starts.size() - kMinTxnsPerCategoryInSaturationWindow;
            cat_window_start = all_cat_attempt1_starts[target_idx];
        }

        uint64_t total = 0;
        uint64_t aborted = 0;
        for (size_t i = 0; i < all_cat_attempt1_starts.size(); ++i) {
            if (all_cat_attempt1_starts[i] >= cat_window_start) {
                total++;
                if (all_cat_attempt1_aborted[i]) {
                    aborted++;
                }
            }
        }

        if (total >= kMinTxnsPerCategoryInSaturationWindow) {
            double rate = static_cast<double>(aborted) / static_cast<double>(total);
            if (rate >= saturation_abort_rate_threshold) {
                return true;
            }
        }
    }
    return false;
}

bool Simulator::CheckStabilityTrends(double window_start, double window_end) const {
    size_t num_cats = workload_.categories.size();
    if (num_cats == 0) return false;

    std::vector<std::vector<DataPoint>> cat_latencies(num_cats);
    std::vector<std::vector<DataPoint>> cat_aborts(num_cats);

    for (const auto& txn : transactions_) {
        if (txn->original_start_timestamp >= window_start && txn->original_start_timestamp <= window_end) {
            size_t c = txn->category_index;
            if (c < num_cats) {
                if ((txn->GetStatus() == TxnStatus::COMMITTED || txn->GetStatus() == TxnStatus::STAGING) && txn->end_timestamp.has_value()) {
                    double lat = txn->end_timestamp.value() - txn->original_start_timestamp;
                    cat_latencies[c].push_back(DataPoint{txn->original_start_timestamp, lat});
                    cat_aborts[c].push_back(DataPoint{txn->original_start_timestamp, txn->attempt_count > 1 ? 1.0 : 0.0});
                } else if (txn->GetStatus() == TxnStatus::ABORTED) {
                    cat_aborts[c].push_back(DataPoint{txn->original_start_timestamp, 1.0});
                }
            }
        }
    }

    for (size_t c = 0; c < num_cats; ++c) {
        auto bucketed_lat = aggregate_into_time_buckets(cat_latencies[c], 100.0);
        if (is_significantly_increasing_time_aware(bucketed_lat)) {
            return true;
        }
        auto bucketed_ab = aggregate_into_time_buckets(cat_aborts[c], 100.0);
        if (is_significantly_increasing_time_aware(bucketed_ab)) {
            return true;
        }
    }
    return false;
}

bool Simulator::HasEnoughTxnsPerCategory(double window_start, double window_end, size_t min_count) const {
    size_t num_cats = workload_.categories.size();
    if (num_cats == 0) return true;

    std::vector<size_t> cat_counts(num_cats, 0);
    for (const auto& txn : transactions_) {
        if (txn->original_start_timestamp >= window_start && txn->original_start_timestamp <= window_end) {
            size_t c = txn->category_index;
            if (c < num_cats) {
                cat_counts[c]++;
            }
        }
    }

    for (size_t c = 0; c < num_cats; ++c) {
        if (workload_.categories[c].second > 0.0 && cat_counts[c] < min_count) {
            return false;
        }
    }
    return true;
}

double Simulator::GetAdjustedTStartForMinTxnCount(double t_start, double t_end) const {
    size_t num_cats = workload_.categories.size();
    if (num_cats == 0) return t_start;

    std::vector<size_t> cat_window_counts(num_cats, 0);
    for (const auto& txn : transactions_) {
        if (txn->original_start_timestamp >= t_start && txn->original_start_timestamp <= t_end) {
            size_t c = txn->category_index;
            if (c < num_cats) {
                cat_window_counts[c]++;
            }
        }
    }

    bool all_sufficient = true;
    for (size_t c = 0; c < num_cats; ++c) {
        if (cat_window_counts[c] < kMinTxnsPerCategoryInStabilityWindow) {
            all_sufficient = false;
            break;
        }
    }

    if (all_sufficient) {
        return t_start;
    }

    std::vector<std::vector<double>> cat_txn_starts(num_cats);
    for (const auto& txn : transactions_) {
        if (txn->original_start_timestamp <= t_end) {
            size_t c = txn->category_index;
            if (c < num_cats) {
                cat_txn_starts[c].push_back(txn->original_start_timestamp);
            }
        }
    }

    double new_t_start = t_start;

    for (size_t c = 0; c < num_cats; ++c) {
        if (cat_window_counts[c] >= kMinTxnsPerCategoryInStabilityWindow) continue;

        auto& starts = cat_txn_starts[c];
        if (starts.empty()) continue;
        std::sort(starts.begin(), starts.end());

        if (starts.size() >= kMinTxnsPerCategoryInStabilityWindow) {
            double req_start = starts[starts.size() - kMinTxnsPerCategoryInStabilityWindow];
            if (req_start < new_t_start) {
                new_t_start = req_start;
            }
        } else {
            double req_start = starts.front();
            if (req_start < new_t_start) {
                new_t_start = req_start;
            }
        }
    }

    return std::max(0.0, new_t_start);
}

SimulationResult Simulator::ComputeResult(double t_start, double t_end, bool is_saturated, bool is_converged) const {
    double t_completed = GetTCompletedUpTo();
    double t_resolved = GetTResolvedUpTo();
    SimulationResult result(current_time_ms_,
                             transactions_.size(),
                             workload_.restart_aborted_txns,
                             t_start,
                             t_end,
                             workload_.kTxnPerSecond,
                             workload_.categories,
                             is_saturated,
                             is_converged,
                             t_completed,
                             t_resolved,
                             total_aborts_count_,
                             cc_.GetDeadlockAbortsCount());

    for (const auto& txn : transactions_) {
        result.Record(txn);
    }

    result.FinalizeAnalysis();
    return result;
}

SimulationResult Simulator::Run() {
    double cutoff = max_simulation_time_cutoff_ms;
    double next_check_time_ms = check_interim_time_ms;
    bool is_saturated = false;
    bool is_converged = false;
    double t_start = 0.0;
    double t_end = 0.0;
    bool stopped = false;

    if (event_queue_.empty() && current_time_ms_ == 0.0 && workload_.kTxnPerSecond > 0.0 && !workload_.categories.empty()) {
        ScheduleEvent(0.0, EventType::TXN_DISPATCH, nullptr);
    }

    while (!event_queue_.empty()) {
        if (current_time_ms_ >= cutoff) {
            double t_comp = GetTCompletedUpTo();
            t_end = t_comp;
            t_start = std::max(0.0, t_comp - stability_interval_ms);
            t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
            stopped = true;
            is_saturated = false;
            is_converged = false;
            break;
        }

        if (current_time_ms_ >= next_check_time_ms) {
            auto now_clock = std::chrono::system_clock::now();
            auto in_time_t = std::chrono::system_clock::to_time_t(now_clock);
            std::tm time_buf;
            localtime_r(&in_time_t, &time_buf);
            std::cout << "[" << std::put_time(&time_buf, "%H:%M:%S") << "] Sim Time: " << current_time_ms_ << " ms" << std::endl;
            double t_res = GetTResolvedUpTo();
            if (t_res >= check_abort_rate_saturation_ms) {
                double sat_start = t_res - check_abort_rate_saturation_ms;
                if (CheckAbortRateSaturation(sat_start, t_res)) {
                    is_saturated = true;
                    is_converged = false;
                    t_start = 0.0;
                    t_end = current_time_ms_;
                    stopped = true;
                    std::cout << "[SATURATION] Abort rate >= " << saturation_abort_rate_threshold << " over last " << check_abort_rate_saturation_ms
                              << "ms at simulation time " << current_time_ms_ << "ms. Stopping simulation.\n";
                    break;
                }
            }

            double t_comp = GetTCompletedUpTo();
            if (t_comp >= stability_interval_ms) {
                double stab_start = std::max(0.0, t_comp - stability_interval_ms);
                stab_start = GetAdjustedTStartForMinTxnCount(stab_start, t_comp);
                bool has_enough_txns = HasEnoughTxnsPerCategory(stab_start, t_comp, kMinTxnsPerCategoryInStabilityWindow);
                bool increasing = CheckStabilityTrends(stab_start, t_comp);

                if (!has_enough_txns || increasing) {
                    next_check_time_ms += check_interim_time_ms;
                } else {
                    is_saturated = false;
                    is_converged = true;
                    t_end = t_comp;
                    t_start = stab_start;
                    stopped = true;
                    std::cout << "[STABLE] Simulation reached stability at " << current_time_ms_
                              << "ms. Window: [" << t_start << ", " << t_end << "]ms.\n";
                    break;
                }
            } else {
                next_check_time_ms += check_interim_time_ms;
            }
        }

        Step();
    }

    if (!stopped) {
        double t_comp = GetTCompletedUpTo();
        t_end = t_comp;
        t_start = std::max(0.0, t_comp - stability_interval_ms);
        t_start = GetAdjustedTStartForMinTxnCount(t_start, t_end);
        is_saturated = false;
        is_converged = false;
    }

    return ComputeResult(t_start, t_end, is_saturated, is_converged);
}

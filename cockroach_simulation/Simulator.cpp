#include "Simulator.h"
#include <iostream>
#include <algorithm>

#include <stdexcept>

Simulator::Simulator() : workload_(), cc_(workload_.seed) {}

Simulator::Simulator(Workload workload)
    : workload_(std::move(workload)), cc_(workload_.seed) {}

double Simulator::GetReadRefreshLatency(const TxnPtr& txn) const {
    if (!txn) {
        throw std::invalid_argument("GetReadRefreshLatency called with nullptr transaction");
    }
    if (!txn->category.is_read_local) {
        return workload_.remote_read_refresh_latency_ms;
    }
    return workload_.uncertainty_refresh_latency_ms;
}

void Simulator::ScheduleEvent(double timestamp_ms, EventType type, const TxnPtr& txn, double target_timestamp, uint32_t region_id) {
    Event evt;
    evt.timestamp_ms = timestamp_ms;
    if (type == EventType::REQUEST_WRITE_INTENT) {
        // Add a random delay between 0 and 5 ms to see how many deadlocks are formed
        std::uniform_real_distribution<double> dist(0.0, 5.0);
        evt.timestamp_ms += dist(rng_);
    }
    evt.event_id = next_event_id_++;
    evt.type = type;
    evt.txn = txn;
    evt.target_timestamp = target_timestamp;
    evt.region_id = region_id;
    event_queue_.push(evt);
}

void Simulator::HandleStatusChange(const TxnStatusChange& change, double event_time_ms) {
    if (!change.txn || change.txn->status == TxnStatus::ABORTED) return;

    if (change.status == TxnEventStatus::READ_SUCCESS) {
        read_phase_success_count_++;

        if (change.txn->write_keys.empty()) {
            // Read-Only Transaction completes and commits!
            change.txn->status = TxnStatus::COMMITTED;
            committed_txns_count_++;
            auto resolved_changes = cc_.OnTxnFinalized(change.txn);
            for (const auto& res_change : resolved_changes) {
                HandleStatusChange(res_change, event_time_ms);
            }
            return;
        }

        // Read-Write Transaction transitions to Write Phase
        std::vector<uint32_t> write_regions;
        for (const auto& key : change.txn->write_keys) {
            if (std::find(write_regions.begin(), write_regions.end(), key.region) == write_regions.end()) {
                write_regions.push_back(key.region);
            }
        }

        change.txn->total_write_regions_count = static_cast<int>(write_regions.size());
        change.txn->completed_write_regions_count = 0;

        double marked_delay = change.txn->category.read_timestamp_marked;

        bool is_multi_region_write = (write_regions.size() > 1);

        for (uint32_t reg_id : write_regions) {
            double arrival_delay = marked_delay;
            // Home region write intent arrives 0.5 WRTT earlier than remote regions for multi-region transactions
            if (is_multi_region_write && reg_id == change.txn->home_region_id) {
                arrival_delay = std::max(0.0, marked_delay - 0.5 * workload_.wrtt_ms);
            }
            ScheduleEvent(event_time_ms + arrival_delay,
                          EventType::REQUEST_WRITE_INTENT,
                          change.txn,
                          0.0,
                          reg_id);
        }
    } else if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ) {
        double refresh_delay = GetReadRefreshLatency(change.txn);
        ScheduleEvent(event_time_ms + refresh_delay,
                      EventType::REQUEST_READ_REFRESH_READ,
                      change.txn,
                      change.new_pushed_timestamp);
    } else if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_WRITE) {
        double refresh_delay = GetReadRefreshLatency(change.txn);
        ScheduleEvent(event_time_ms + refresh_delay,
                      EventType::REQUEST_READ_REFRESH_WRITE,
                      change.txn,
                      change.new_pushed_timestamp);
    } else if (change.status == TxnEventStatus::WRITE_SUCCESS) {
        change.txn->completed_write_regions_count++;
        if (change.txn->IsWritePhaseComplete()) {
            double write_stored_delay = change.txn->category.write_intent_stored;
            ScheduleEvent(event_time_ms + write_stored_delay,
                          EventType::REQUEST_COMMIT,
                          change.txn);
        }
    } else if (change.status == TxnEventStatus::ABORTED) {
        change.txn->status = TxnStatus::ABORTED;
        aborted_txns_count_++;
        auto resolved_changes = cc_.OnTxnFinalized(change.txn);
        for (const auto& res_change : resolved_changes) {
            HandleStatusChange(res_change, event_time_ms);
        }
    }
}

void Simulator::DispatchTxn(const TxnPtr& txn, double dispatch_time_ms) {
    if (!txn) return;
    total_dispatched_txns_++;
    transactions_.push_back(txn);

    txn->start_timestamp = dispatch_time_ms;
    txn->commit_timestamp = dispatch_time_ms;
    txn->uncertainty_window_end_ms_ = dispatch_time_ms + workload_.max_clock_offset_ms;
    txn->status = TxnStatus::ACTIVE;
    txn->total_write_regions_count = 0;
    txn->completed_write_regions_count = 0;

    double p1_latency = txn->category.no_contention_phase_1;
    ScheduleEvent(dispatch_time_ms + p1_latency, EventType::REQUEST_READ, txn);
}

bool Simulator::Step() {
    if (event_queue_.empty()) {
        return false;
    }

    Event evt = event_queue_.top();
    event_queue_.pop();

    current_time_ms_ = evt.timestamp_ms;
    const TxnPtr& txn = evt.txn;

    if (txn && txn->status == TxnStatus::ABORTED) {
        return true;
    }

    switch (evt.type) {
        case EventType::TXN_DISPATCH: {
            if (workload_.kTxnPerSecond > 0.0 && !workload_.categories.empty()) {
                auto new_txn = std::make_shared<Transaction>(workload_.GetNextTxn(current_time_ms_));
                transactions_.push_back(new_txn);
                total_dispatched_txns_++;

                new_txn->start_timestamp = current_time_ms_;
                new_txn->commit_timestamp = current_time_ms_;
                new_txn->uncertainty_window_end_ms_ = current_time_ms_ + workload_.max_clock_offset_ms;
                new_txn->status = TxnStatus::ACTIVE;
                new_txn->total_write_regions_count = 0;
                new_txn->completed_write_regions_count = 0;

                double p1_latency = new_txn->category.no_contention_phase_1;
                ScheduleEvent(current_time_ms_ + p1_latency, EventType::REQUEST_READ, new_txn);

                double inter_arrival_ms = 1000.0 / workload_.kTxnPerSecond;
                double next_arrival_time = current_time_ms_ + inter_arrival_ms;
                if (next_arrival_time <= workload_.min_simulation_duration_ms) {
                    ScheduleEvent(next_arrival_time, EventType::TXN_DISPATCH, nullptr);
                }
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
            read_refresh_attempts_++;
            bool refresh_ok = cc_.VerifyReadRefreshSuccessful(txn, evt.target_timestamp);

            if (refresh_ok) {
                read_refresh_success_count_++;
                txn->commit_timestamp = evt.target_timestamp;

                // Re-evaluate RequestRead at new timestamp
                auto reeval_res = cc_.RequestRead(txn);
                if (reeval_res.has_value()) {
                    if (reeval_res->status == TxnEventStatus::READ_SUCCESS) {
                        HandleStatusChange(*reeval_res, current_time_ms_);
                    } else if (reeval_res->status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_READ) {
                        // CockroachDB rule: A second timestamp push during read phase triggers an ABORT!
                        txn->status = TxnStatus::ABORTED;
                        aborted_txns_count_++;
                        auto resolved_changes = cc_.OnTxnFinalized(txn);
                        for (const auto& res_change : resolved_changes) {
                            HandleStatusChange(res_change, current_time_ms_);
                        }
                    } else if (reeval_res->status == TxnEventStatus::ABORTED) {
                        HandleStatusChange(*reeval_res, current_time_ms_);
                    }
                }
            } else {
                // Read refresh failed due to overwrite
                txn->status = TxnStatus::ABORTED;
                aborted_txns_count_++;
                auto resolved_changes = cc_.OnTxnFinalized(txn);
                for (const auto& res_change : resolved_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }
            }
            break;
        }

        case EventType::REQUEST_WRITE_INTENT: {
            auto write_changes = cc_.RequestWrite(txn, evt.region_id);
            for (const auto& change : write_changes) {
                HandleStatusChange(change, current_time_ms_);
            }
            break;
        }

        case EventType::REQUEST_READ_REFRESH_WRITE: {
            write_refresh_attempts_++;
            bool refresh_ok = cc_.VerifyReadRefreshSuccessful(txn, evt.target_timestamp);

            if (refresh_ok) {
                write_refresh_success_count_++;

                // Remove old write intents placed at old commit_timestamp and unblock dependents
                auto old_intent_changes = cc_.RemoveTxnWriteIntents(txn);
                for (const auto& res_change : old_intent_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }

                txn->commit_timestamp = evt.target_timestamp;

                std::vector<uint32_t> write_regions;
                for (const auto& key : txn->write_keys) {
                    if (std::find(write_regions.begin(), write_regions.end(), key.region) == write_regions.end()) {
                        write_regions.push_back(key.region);
                    }
                }

                txn->completed_write_regions_count = 0;

                for (uint32_t reg_id : write_regions) {
                    auto write_changes = cc_.RequestWrite(txn, reg_id);
                    for (const auto& change : write_changes) {
                        if (change.status == TxnEventStatus::READ_REFRESH_NEEDED_FOR_WRITE) {
                            txn->status = TxnStatus::ABORTED;
                            aborted_txns_count_++;
                            auto resolved_changes = cc_.OnTxnFinalized(txn);
                            for (const auto& res_change : resolved_changes) {
                                HandleStatusChange(res_change, current_time_ms_);
                            }
                            break;
                        }
                        HandleStatusChange(change, current_time_ms_);
                    }
                    if (txn->status == TxnStatus::ABORTED) break;
                }
            } else {
                txn->status = TxnStatus::ABORTED;
                aborted_txns_count_++;
                auto resolved_changes = cc_.OnTxnFinalized(txn);
                for (const auto& res_change : resolved_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }
            }
            break;
        }

        case EventType::REQUEST_COMMIT: {
            txn->status = TxnStatus::COMMITTED;
            committed_txns_count_++;

            double commit_delay = txn->category.no_contention_phase_2;

            ScheduleEvent(current_time_ms_ + commit_delay, EventType::INTENT_RESOLUTION, txn);
            break;
        }

        case EventType::INTENT_RESOLUTION: {
            auto resolved_changes = cc_.OnTxnFinalized(txn);
            for (const auto& res_change : resolved_changes) {
                HandleStatusChange(res_change, current_time_ms_);
            }
            break;
        }

        case EventType::TXN_ABORT: {
            if (txn->status != TxnStatus::ABORTED) {
                txn->status = TxnStatus::ABORTED;
                aborted_txns_count_++;
                auto resolved_changes = cc_.OnTxnFinalized(txn);
                for (const auto& res_change : resolved_changes) {
                    HandleStatusChange(res_change, current_time_ms_);
                }
            }
            break;
        }
    }

    CheckAndRunMVCCGarbageCollection();
    return true;
}

double Simulator::GetLowestActiveTxnTimestamp() const {
    double lowest_ts = current_time_ms_;
    for (const auto& txn : transactions_) {
        if (txn && txn->status == TxnStatus::ACTIVE) {
            lowest_ts = std::min(lowest_ts, txn->commit_timestamp);
        }
    }
    return lowest_ts;
}

void Simulator::CheckAndRunMVCCGarbageCollection() {
    double lowest_active_ts = GetLowestActiveTxnTimestamp();
    if (lowest_active_ts - last_mvcc_gc_watermark_ts_ >= kMvccGcWatermarkIntervalMs) {
        cc_.GarbageCollectMVCC(lowest_active_ts);
        last_mvcc_gc_watermark_ts_ = lowest_active_ts;
    }
}

void Simulator::Run(double max_time_ms) {
    double cutoff_time = (max_time_ms >= 0.0) ? max_time_ms : workload_.min_simulation_duration_ms;

    if (event_queue_.empty() && current_time_ms_ == 0.0 && workload_.kTxnPerSecond > 0.0 && !workload_.categories.empty()) {
        ScheduleEvent(0.0, EventType::TXN_DISPATCH, nullptr);
    }

    while (!event_queue_.empty()) {
        if (cutoff_time >= 0.0 && event_queue_.top().timestamp_ms > cutoff_time) {
            break;
        }
        Step();
    }
}

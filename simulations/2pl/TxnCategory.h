#pragma once

#include <cstdint>
#include <memory>
#include <set>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    double no_locks_1_latency_ms;
    double read_only_locks_latency_ms;
    double read_write_locks_latency_ms;
    double is_sent_remotely_pct{0.0};
    // How much of the 2*epsilon uncertainty window has already elapsed by the time the coordinator
    // decides to commit, so the commit wait still owed is max(0, 2*epsilon - this). Exported by the
    // analytical model as the last Spanner phase latency; see
    // SpannerNetworkingOnlyLatencyAndAbortEstimator::GetMinTimeSinceTLatestMs.
    double min_time_since_t_latest_ms{0.0};
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    TxnCategory(double no_locks_1_latency = 0.0,
                double read_only_latency = 0.0,
                double read_write_latency = 0.0,
                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {},
                double sent_remotely_pct = 0.0,
                double min_time_since_t_latest = 0.0)
        : no_locks_1_latency_ms(no_locks_1_latency),
          read_only_locks_latency_ms(read_only_latency),
          read_write_locks_latency_ms(read_write_latency),
          is_sent_remotely_pct(sent_remotely_pct),
          min_time_since_t_latest_ms(min_time_since_t_latest),
          table_data_access_patterns(std::move(access_patterns)),
          has_writes_(CountKeys(table_data_access_patterns, /*reads=*/false) > 0) {}

    TxnCategory(double read_only_latency,
                double read_write_latency,
                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns,
                double sent_remotely_pct = 0.0,
                double min_time_since_t_latest = 0.0)
        : no_locks_1_latency_ms(0.0),
          read_only_locks_latency_ms(read_only_latency),
          read_write_locks_latency_ms(read_write_latency),
          is_sent_remotely_pct(sent_remotely_pct),
          min_time_since_t_latest_ms(min_time_since_t_latest),
          table_data_access_patterns(std::move(access_patterns)),
          has_writes_(CountKeys(table_data_access_patterns, /*reads=*/false) > 0) {}

    // Under 2PL the write locks are held for the whole read-write phase.
    double GetLockHoldingPhaseLength() const {
        return read_write_locks_latency_ms;
    }

    bool HasWrites() const { return has_writes_; }

    /// Whether every written key is pinned to one and the same region. A global pattern that
    /// writes can land anywhere, so it counts as multi-region.
    bool WritesSingleRegion() const {
        std::set<uint32_t> regions;
        for (const auto& pat : table_data_access_patterns) {
            if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pat)) {
                if (global->kNumKeysToWrite > 0) return false;
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pat)) {
                for (const auto& [r_id, access] : regional->kRegionAccessPatterns) {
                    if (access.kNumKeysToWrite > 0) regions.insert(r_id);
                }
            }
        }
        return regions.size() == 1;
    }
    bool IsRO() const { return !HasWrites(); }

private:
    bool has_writes_{false};
};

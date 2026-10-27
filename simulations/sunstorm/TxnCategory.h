#pragma once

#include <cstdint>
#include <memory>
#include <set>
#include <utility>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

class TxnCategory {
public:
    uint32_t home_region_id{0};
    bool is_random_home_region{false};
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    /// @p wrtt_ms and @p multi_region_replication set only the lock hold time, for the lock
    /// utilisation estimate; the simulator takes both from the workload.
    explicit TxnCategory(uint32_t home_region = 0,
                         std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {},
                         bool random_home_region = false,
                         double wrtt_ms = 0.0,
                         bool multi_region_replication = false)
        : home_region_id(home_region),
          is_random_home_region(random_home_region),
          table_data_access_patterns(std::move(access_patterns)) {
        has_reads_ = CountKeys(table_data_access_patterns, true) > 0;
        has_writes_ = CountKeys(table_data_access_patterns, false) > 0;
        is_multi_region_ = AccessesSeveralRegions();
        // From local validation to commit, plus 1 WRTT of replication under multi-region replication.
        lock_holding_phase_length_ms_ = (multi_region_replication ? 1.0 : 0.0) * wrtt_ms +
                                        (is_multi_region_ ? 0.5 * wrtt_ms : 0.0);
    }

    bool HasReads() const { return has_reads_; }
    bool HasWrites() const { return has_writes_; }
    /// Whether its txns access more than one region. A global pattern draws keys from every
    /// region, so it counts as multi-region even though a txn may land in one by chance.
    bool IsMultiRegion() const { return is_multi_region_; }
    /// How long a txn holds a written key in PREPARED, for the lock utilisation estimate.
    double GetLockHoldingPhaseLength() const { return lock_holding_phase_length_ms_; }

private:
    bool has_reads_{false};
    bool has_writes_{false};
    bool is_multi_region_{false};
    double lock_holding_phase_length_ms_{0.0};

    bool AccessesSeveralRegions() const {
        std::set<uint32_t> regions;
        for (const auto& pattern : table_data_access_patterns) {
            if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pattern)) {
                if (global->kNumKeysToRead + global->kNumKeysToWrite > 0) return true;
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
                for (const auto& [region, access] : regional->kRegionAccessPatterns) {
                    if (access.kNumKeysToRead + access.kNumKeysToWrite > 0) regions.insert(region);
                }
            }
        }
        return regions.size() > 1;
    }
};

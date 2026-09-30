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
    double total_abort_latency_ms{0.0};
    /// Filled in by Workload from its read/compute/write times.
    double single_attempt_latency_ms{0.0};
    std::vector<std::shared_ptr<TxnTableDataAccessPattern>> table_data_access_patterns;

    explicit TxnCategory(uint32_t home_region = 0,
                         std::vector<std::shared_ptr<TxnTableDataAccessPattern>> access_patterns = {},
                         bool random_home_region = false,
                         double total_abort_latency = 0.0)
        : home_region_id(home_region),
          is_random_home_region(random_home_region),
          total_abort_latency_ms(total_abort_latency),
          table_data_access_patterns(std::move(access_patterns)) {
        has_reads_ = CountKeys(true) > 0;
        has_writes_ = CountKeys(false) > 0;
    }

    static bool IsMultiRegion(
        const std::vector<std::shared_ptr<TxnTableDataAccessPattern>>& patterns,
        uint32_t db_total_region_count = 1) {
        std::set<uint32_t> distinct_regions;
        for (const auto& pat : patterns) {
            if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pat)) {
                if (db_total_region_count > 1 && (global->kNumKeysToRead + global->kNumKeysToWrite > 0)) {
                    return true;
                }
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pat)) {
                for (const auto& [r_id, access] : regional->kRegionAccessPatterns) {
                    if (access.kNumKeysToRead > 0 || access.kNumKeysToWrite > 0) {
                        distinct_regions.insert(r_id);
                    }
                }
            }
        }
        return distinct_regions.size() > 1;
    }

    bool HasReads() const { return has_reads_; }
    bool HasWrites() const { return has_writes_; }

private:
    bool has_reads_{false};
    bool has_writes_{false};

    uint64_t CountKeys(bool reads) const {
        uint64_t n = 0;
        for (const auto& pat : table_data_access_patterns) {
            if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pat)) {
                n += reads ? global->kNumKeysToRead : global->kNumKeysToWrite;
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pat)) {
                for (const auto& [r_id, access] : regional->kRegionAccessPatterns) {
                    n += reads ? access.kNumKeysToRead : access.kNumKeysToWrite;
                }
            }
        }
        return n;
    }
};

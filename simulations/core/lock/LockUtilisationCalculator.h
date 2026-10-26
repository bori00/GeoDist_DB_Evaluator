#pragma once

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

// Analytical write-lock utilisation, shared by 2PL, Cockroach and Sunstorm.
//
// For each table and region this estimates the fraction of time a key's write
// lock is held, as the sum over categories of
//     arrival rate  x  P(the category writes this table in this region)  x  lock hold time.
//
// The only protocol-specific input is the lock hold time, which each simulator's
// TxnCategory reports through GetLockHoldingPhaseLength(): the read-write phase
// under 2PL, the write-intent plus staging phases under Cockroach, and the time a
// key stays PREPARED under Sunstorm.

namespace sim_core {

struct LockUtilisationResult {
    struct Entry {
        std::string table_name;
        uint32_t region_id;
        double write_lock_utilisation;
    };

    std::vector<Entry> entries;
    std::map<std::string, std::map<uint32_t, double>> utilisations;

    bool ExportCsv(const std::string& csv_filepath) const {
        std::ofstream file(csv_filepath);
        if (!file.is_open()) {
            std::cerr << "Failed to open CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        file << "table_name,region_id,write_lock_utilisation\n";
        for (const auto& entry : entries) {
            file << entry.table_name << ","
                 << entry.region_id << ","
                 << entry.write_lock_utilisation << "\n";
        }

        file.close();
        return true;
    }

    void PrintSummary() const {
        std::cout << "\n====================================================\n";
        std::cout << "           LOCK UTILISATION CALCULATOR              \n";
        std::cout << "====================================================\n";
        for (const auto& entry : entries) {
            std::cout << "Table: " << entry.table_name
                      << ", Region: " << entry.region_id
                      << " -> Write Lock Utilisation: " << entry.write_lock_utilisation << "\n";
        }
        std::cout << "====================================================\n";
    }
};

/**
 * @brief Computes per-table, per-region write-lock utilisation for a workload.
 * @tparam WorkloadT The simulator's workload type; its categories must expose
 *         GetLockHoldingPhaseLength() and table_data_access_patterns.
 */
template <typename WorkloadT>
class LockUtilisationCalculator {
public:
    const WorkloadT& workload;

    explicit LockUtilisationCalculator(const WorkloadT& wl)
        : workload(wl) {}

    LockUtilisationResult Calculate() const {
        LockUtilisationResult result;

        double total_weight = 0.0;
        for (const auto& cat_pair : workload.categories) {
            total_weight += cat_pair.second;
        }

        for (const auto& [table_name, table] : workload.db.kTables) {
            uint32_t num_keys_per_region = table.kNumKeysPerRegion;
            uint32_t num_regions = workload.db.kNumRegions;

            for (uint32_t r = 0; r < num_regions; ++r) {
                double key_write_lock_utilisation = 0.0;

                for (const auto& cat_pair : workload.categories) {
                    const auto& category = cat_pair.first;
                    double weight = cat_pair.second;

                    double category_prob = (total_weight > 0.0) ? (weight / total_weight) : 0.0;
                    double lambda_c = workload.kTxnPerSecond * category_prob; // txns per second
                    double T_c = category.GetLockHoldingPhaseLength() / 1000.0; // write lock duration in seconds

                    double prob_none_write = 1.0;
                    for (const auto& pattern : category.table_data_access_patterns) {
                        if (!pattern || pattern->kTableName != table_name) {
                            continue;
                        }

                        if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pattern)) {
                            double total_keys = static_cast<double>(num_regions) * static_cast<double>(num_keys_per_region);
                            if (total_keys > 0.0 && global->kNumKeysToWrite > 0) {
                                double p_miss = 1.0 - (1.0 / total_keys);
                                prob_none_write *= std::pow(p_miss, global->kNumKeysToWrite);
                            }
                        } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
                            auto reg_it = regional->kRegionAccessPatterns.find(r);
                            if (reg_it != regional->kRegionAccessPatterns.end() && num_keys_per_region > 0) {
                                uint32_t num_writes = reg_it->second.kNumKeysToWrite;
                                if (num_writes > 0) {
                                    double p_miss = 1.0 - (1.0 / static_cast<double>(num_keys_per_region));
                                    prob_none_write *= std::pow(p_miss, num_writes);
                                }
                            }
                        }
                    }

                    double P_c = 1.0 - prob_none_write;
                    key_write_lock_utilisation += lambda_c * P_c * T_c;
                }

                result.entries.push_back(LockUtilisationResult::Entry{table_name, r, key_write_lock_utilisation});
                result.utilisations[table_name][r] = key_write_lock_utilisation;
            }
        }

        return result;
    }
};

/// For protocols that hold no locks, such as DSQL's optimistic concurrency control: nothing to
/// estimate, so the batch runner never prunes a workload for lock over-subscription.
template <typename WorkloadT>
class NoLockUtilisationCalculator {
public:
    explicit NoLockUtilisationCalculator(const WorkloadT&) {}
    LockUtilisationResult Calculate() const { return {}; }
};

}  // namespace sim_core

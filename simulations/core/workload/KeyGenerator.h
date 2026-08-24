#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <set>
#include <vector>
#include "simulations/core/workload/Key.h"
#include "simulations/core/workload/TxnTableDataAccessPattern.h"

// Picks the keys one transaction reads and writes, from its category's access
// patterns. Shared by all 5 simulators.
//
// The draws happen in a fixed order -- patterns in order, global before
// regional, reads before writes, regions in map order -- and duplicates are
// redrawn rather than skipped. Every published result depends on reproducing
// that sequence exactly, so do not reorder or "optimise" the loops.

namespace sim_core {

struct GeneratedKeys {
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;
};

/**
 * @brief Draws the read and write key sets for one transaction.
 * @tparam DatabaseT Any type exposing kTables and kNumRegions.
 * @param patterns The category's table access patterns.
 * @param db The database the workload runs against.
 * @param rng The workload's generator; advanced in place.
 */
template <typename PatternListT, typename DatabaseT>
GeneratedKeys GenerateKeys(const PatternListT& patterns, const DatabaseT& db, std::mt19937& rng) {
    GeneratedKeys out;

    for (const auto& pattern : patterns) {
        auto it = db.kTables.find(pattern->kTableName);
        if (it == db.kTables.end()) {
            continue;
        }
        uint32_t num_keys_per_region = it->second.kNumKeysPerRegion;
        uint32_t num_regions = db.kNumRegions;

        if (num_keys_per_region == 0 || num_regions == 0) {
            continue;
        }

        if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pattern)) {
            std::uniform_int_distribution<uint32_t> region_dist(0, num_regions - 1);
            std::uniform_int_distribution<uint32_t> key_dist(0, num_keys_per_region - 1);

            std::set<Key> read_keys_set(out.read_keys.begin(), out.read_keys.end());
            size_t target_read_size = out.read_keys.size() + global->kNumKeysToRead;
            while (read_keys_set.size() < target_read_size) {
                Key k{global->kTableName, region_dist(rng), key_dist(rng)};
                if (read_keys_set.insert(k).second) {
                    out.read_keys.push_back(k);
                }
            }

            std::set<Key> write_keys_set(out.write_keys.begin(), out.write_keys.end());
            size_t target_write_size = out.write_keys.size() + global->kNumKeysToWrite;
            while (write_keys_set.size() < target_write_size) {
                Key k{global->kTableName, region_dist(rng), key_dist(rng)};
                if (write_keys_set.insert(k).second) {
                    out.write_keys.push_back(k);
                }
            }
        } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
            std::uniform_int_distribution<uint32_t> key_dist(0, num_keys_per_region - 1);

            for (const auto& [region_id, access] : regional->kRegionAccessPatterns) {
                std::set<Key> read_keys_set(out.read_keys.begin(), out.read_keys.end());
                size_t target_read_size = out.read_keys.size() + access.kNumKeysToRead;
                while (read_keys_set.size() < target_read_size) {
                    Key k{regional->kTableName, region_id, key_dist(rng)};
                    if (read_keys_set.insert(k).second) {
                        out.read_keys.push_back(k);
                    }
                }

                std::set<Key> write_keys_set(out.write_keys.begin(), out.write_keys.end());
                size_t target_write_size = out.write_keys.size() + access.kNumKeysToWrite;
                while (write_keys_set.size() < target_write_size) {
                    Key k{regional->kTableName, region_id, key_dist(rng)};
                    if (write_keys_set.insert(k).second) {
                        out.write_keys.push_back(k);
                    }
                }
            }
        }
    }

    return out;
}

}  // namespace sim_core

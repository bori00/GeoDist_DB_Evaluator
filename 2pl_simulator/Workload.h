#pragma once

#include <cstdint>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "TxnTableDataAccessPattern.h"

class Workload {
public:
    double kTxnPerSecond;
    std::vector<std::pair<TxnCategory, double>> categories;
    const Database& db;

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             const Database& database,
             uint32_t seed = std::random_device{}())
        : kTxnPerSecond(txn_per_second),
          categories(std::move(categories)),
          db(database),
          rng_(seed) {
        init_distribution();
    }

    Transaction GetNextTxn() const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }

        size_t cat_idx = dist_(rng_);
        const auto& category = categories[cat_idx].first;

        Transaction txn;
        txn.txn_id = next_txn_id_++;
        txn.category = category;

        for (const auto& pattern : category.table_data_access_patterns) {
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

                for (uint32_t i = 0; i < global->kNumKeysToRead; ++i) {
                    txn.read_keys.push_back(Key{global->kTableName, region_dist(rng_), key_dist(rng_)});
                }
                for (uint32_t i = 0; i < global->kNumKeysToWrite; ++i) {
                    txn.write_keys.push_back(Key{global->kTableName, region_dist(rng_), key_dist(rng_)});
                }
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
                std::uniform_int_distribution<uint32_t> key_dist(0, num_keys_per_region - 1);

                for (const auto& [region_id, access] : regional->kRegionAccessPatterns) {
                    for (uint32_t i = 0; i < access.kNumKeysToRead; ++i) {
                        txn.read_keys.push_back(Key{regional->kTableName, region_id, key_dist(rng_)});
                    }
                    for (uint32_t i = 0; i < access.kNumKeysToWrite; ++i) {
                        txn.write_keys.push_back(Key{regional->kTableName, region_id, key_dist(rng_)});
                    }
                }
            }
        }

        txn.read_keys_to_acquire_count_ = static_cast<int>(txn.read_keys.size());
        txn.write_keys_to_acquire_count_ = static_cast<int>(txn.write_keys.size());

        return txn;
    }

private:
    mutable std::mt19937 rng_;
    mutable std::discrete_distribution<size_t> dist_;
    mutable TxnId next_txn_id_{1};

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        if (weights.empty()) {
            weights.push_back(1.0);
        }
        dist_ = std::discrete_distribution<size_t>(weights.begin(), weights.end());
    }
};

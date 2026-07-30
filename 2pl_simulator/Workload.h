#pragma once

#include <cstdint>
#include <fstream>
#include <json/json.h>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "TxnTableDataAccessPattern.h"

class Workload {
public:
    std::string name{""};
    double kTxnPerSecond{1.0};
    double simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};
    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double duration_ms = 1000.0,
             uint32_t seed = std::random_device{}(),
             std::string wl_name = "",
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          simulation_duration_ms(duration_ms),
          restart_aborted_txns(restart_aborted),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed) {
        init_distribution();
    }

    Workload(std::string wl_name,
             double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double duration_ms = 1000.0,
             uint32_t seed = std::random_device{}(),
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          simulation_duration_ms(duration_ms),
          restart_aborted_txns(restart_aborted),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed) {
        init_distribution();
    }

    static Workload FromJson(const Json::Value& root, uint32_t seed = std::random_device{}()) {
        if (!root.isObject()) {
            throw std::runtime_error("Root JSON must be an object");
        }

        std::string name = root.get("name", "").asString();
        double txn_per_second = root.get("txn_per_second", 1.0).asDouble();
        double duration_ms = root.get("simulation_duration_ms", 1000.0).asDouble();
        uint32_t num_regions = root.get("num_regions", 1).asUInt();
        bool restart_aborted = root.get("restart_aborted_txns", false).asBool();

        std::map<std::string, Table> tables_map;
        if (root.isMember("tables") && root["tables"].isArray()) {
            for (const auto& table_val : root["tables"]) {
                std::string name = table_val.get("name", "").asString();
                uint32_t num_keys = table_val.get("num_keys_per_region", 100).asUInt();
                if (!name.empty()) {
                    tables_map.emplace(name, Table(num_keys));
                }
            }
        }
        Database database(num_regions, std::move(tables_map));

        std::vector<std::pair<TxnCategory, double>> cat_list;
        if (root.isMember("categories") && root["categories"].isArray()) {
            for (const auto& cat_val : root["categories"]) {
                double weight = cat_val.get("weight", 1.0).asDouble();
                double no_locks_1_lat = cat_val.get("no_locks_1_latency_ms", 0.0).asDouble();
                double read_lat = cat_val.get("read_only_locks_latency_ms", 0.0).asDouble();
                double write_lat = cat_val.get("read_write_locks_latency_ms", 0.0).asDouble();

                std::vector<std::shared_ptr<TxnTableDataAccessPattern>> patterns;
                if (cat_val.isMember("access_patterns") && cat_val["access_patterns"].isArray()) {
                    for (const auto& pat_val : cat_val["access_patterns"]) {
                        std::string type = pat_val.get("type", "global").asString();
                        std::string table_name = pat_val.get("table_name", "").asString();

                        if (type == "global") {
                            uint32_t num_read = pat_val.get("num_keys_to_read", 0).asUInt();
                            uint32_t num_write = pat_val.get("num_keys_to_write", 0).asUInt();
                            patterns.push_back(std::make_shared<GlobalTxnTableDataAccessPattern>(
                                table_name, num_read, num_write
                            ));
                        } else if (type == "regional") {
                            std::map<uint32_t, RegionAccessPattern> reg_patterns;
                            if (pat_val.isMember("regions") && pat_val["regions"].isArray()) {
                                for (const auto& reg_val : pat_val["regions"]) {
                                    uint32_t r_id = reg_val.get("region_id", 0).asUInt();
                                    uint32_t num_read = reg_val.get("num_keys_to_read", 0).asUInt();
                                    uint32_t num_write = reg_val.get("num_keys_to_write", 0).asUInt();
                                    reg_patterns[r_id] = RegionAccessPattern{num_read, num_write};
                                }
                            }
                            patterns.push_back(std::make_shared<RegionalTxnTableDataAccessPattern>(
                                table_name, std::move(reg_patterns)
                            ));
                        }
                    }
                }

                TxnCategory category(no_locks_1_lat, read_lat, write_lat, std::move(patterns));
                cat_list.push_back({category, weight});
            }
        }

        return Workload(txn_per_second, std::move(cat_list), std::move(database), duration_ms, seed, name, restart_aborted);
    }

    static Workload LoadFromJsonFile(const std::string& filepath, uint32_t seed = std::random_device{}()) {
        std::ifstream file(filepath);
        if (!file.is_open()) {
            throw std::runtime_error("Could not open workload JSON file: " + filepath);
        }
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        if (!Json::parseFromStream(builder, file, &root, &errs)) {
            throw std::runtime_error("Failed to parse workload JSON file '" + filepath + "': " + errs);
        }
        return FromJson(root, seed);
    }

    Transaction GetNextTxn(double start_time = 0.0) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }

        size_t cat_idx = dist_(rng_);
        const auto& category = categories[cat_idx].first;

        Transaction txn(next_txn_id_++, category, {}, {}, start_time, cat_idx);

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

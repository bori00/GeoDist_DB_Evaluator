#pragma once

#include <cstdint>
#include <fstream>
#include <json/json.h>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "sim_core/workload/Database.h"
#include "sim_core/workload/Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "sim_core/workload/TxnTableDataAccessPattern.h"

// Fixed default RNG seed so that repeated runs of the same workload produce
// identical results. Must stay in sync with the other simulators' defaults.
constexpr uint32_t kDefaultWorkloadSeed = 42;

class Workload {
public:
    std::string name{""};
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};
    double kWRTTMs{0.0};
    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double min_duration_ms = 1000.0,
             uint32_t seed = kDefaultWorkloadSeed,
             std::string wl_name = "",
             bool restart_aborted = false,
             double wrtt_ms = 0.0)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed) {
        init_distribution();
    }

    Workload(std::string wl_name,
             double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double min_duration_ms = 1000.0,
             uint32_t seed = kDefaultWorkloadSeed,
             bool restart_aborted = false,
             double wrtt_ms = 0.0)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed) {
        init_distribution();
    }

    static Workload FromJson(const Json::Value& root, uint32_t seed = kDefaultWorkloadSeed) {
        if (!root.isObject()) {
            throw std::runtime_error("Root JSON must be an object");
        }

        auto check_field = [](const Json::Value& obj, const std::string& field, const std::string& ctx) {
            if (!obj.isMember(field)) {
                throw std::runtime_error("Missing required field '" + field + "' in " + ctx);
            }
        };

        check_field(root, "name", "workload root JSON");
        check_field(root, "txn_per_second", "workload root JSON");
        check_field(root, "min_simulation_duration_ms", "workload root JSON");
        check_field(root, "num_regions", "workload root JSON");
        check_field(root, "restart_aborted_txns", "workload root JSON");
        check_field(root, "tables", "workload root JSON");
        check_field(root, "categories", "workload root JSON");

        if (!root.isMember("wrtt_ms") && !root.isMember("kWRTTMs")) {
            throw std::runtime_error("Missing required field 'wrtt_ms' in workload root JSON");
        }
        double wrtt_ms = root.isMember("wrtt_ms") ? root["wrtt_ms"].asDouble() : root["kWRTTMs"].asDouble();

        double min_duration_ms = root["min_simulation_duration_ms"].asDouble();

        if (!root["tables"].isArray()) {
            throw std::runtime_error("Field 'tables' in workload JSON must be an array");
        }
        if (!root["categories"].isArray()) {
            throw std::runtime_error("Field 'categories' in workload JSON must be an array");
        }

        std::string name = root["name"].asString();
        double txn_per_second = root["txn_per_second"].asDouble();
        uint32_t num_regions = root["num_regions"].asUInt();
        bool restart_aborted = root["restart_aborted_txns"].asBool();

        std::map<std::string, Table> tables_map;
        for (const auto& table_val : root["tables"]) {
            if (!table_val.isObject()) {
                throw std::runtime_error("Element in 'tables' array must be an object");
            }
            check_field(table_val, "name", "table object");
            check_field(table_val, "num_keys_per_region", "table object");

            std::string t_name = table_val["name"].asString();
            uint32_t num_keys = table_val["num_keys_per_region"].asUInt();
            if (!t_name.empty()) {
                tables_map.emplace(t_name, Table(num_keys));
            }
        }
        Database database(num_regions, std::move(tables_map));

        std::vector<std::pair<TxnCategory, double>> cat_list;
        for (const auto& cat_val : root["categories"]) {
            if (!cat_val.isObject()) {
                throw std::runtime_error("Element in 'categories' array must be an object");
            }
            check_field(cat_val, "weight", "category object");
            check_field(cat_val, "no_locks_1_latency_ms", "category object");
            check_field(cat_val, "read_only_locks_latency_ms", "category object");
            check_field(cat_val, "read_write_locks_latency_ms", "category object");
            check_field(cat_val, "access_patterns", "category object");

            if (!cat_val["access_patterns"].isArray()) {
                throw std::runtime_error("Field 'access_patterns' in category object must be an array");
            }

            double weight = cat_val["weight"].asDouble();
            if (weight <= 0.0) {
                continue;
            }
            double no_locks_1_lat = cat_val["no_locks_1_latency_ms"].asDouble();
            double read_lat = cat_val["read_only_locks_latency_ms"].asDouble();
            double write_lat = cat_val["read_write_locks_latency_ms"].asDouble();
            double is_sent_remotely_pct = 0.0;
            if (cat_val.isMember("is_sent_remotely_pct")) {
                is_sent_remotely_pct = cat_val["is_sent_remotely_pct"].asDouble();
            } else if (cat_val.isMember("sent_remotely_pct")) {
                is_sent_remotely_pct = cat_val["sent_remotely_pct"].asDouble();
            }

            std::vector<std::shared_ptr<TxnTableDataAccessPattern>> patterns;
            for (const auto& pat_val : cat_val["access_patterns"]) {
                if (!pat_val.isObject()) {
                    throw std::runtime_error("Element in 'access_patterns' array must be an object");
                }
                check_field(pat_val, "type", "access pattern object");
                check_field(pat_val, "table_name", "access pattern object");

                std::string type = pat_val["type"].asString();
                std::string table_name = pat_val["table_name"].asString();

                if (type == "global") {
                    check_field(pat_val, "num_keys_to_read", "global access pattern object");
                    check_field(pat_val, "num_keys_to_write", "global access pattern object");

                    uint32_t num_read = pat_val["num_keys_to_read"].asUInt();
                    uint32_t num_write = pat_val["num_keys_to_write"].asUInt();
                    patterns.push_back(std::make_shared<GlobalTxnTableDataAccessPattern>(
                        table_name, num_read, num_write
                    ));
                } else if (type == "regional") {
                    check_field(pat_val, "regions", "regional access pattern object");
                    if (!pat_val["regions"].isArray()) {
                        throw std::runtime_error("Field 'regions' in regional access pattern must be an array");
                    }

                    std::map<uint32_t, RegionAccessPattern> reg_patterns;
                    for (const auto& reg_val : pat_val["regions"]) {
                        if (!reg_val.isObject()) {
                            throw std::runtime_error("Element in 'regions' array must be an object");
                        }
                        check_field(reg_val, "region_id", "region access pattern object");
                        check_field(reg_val, "num_keys_to_read", "region access pattern object");
                        check_field(reg_val, "num_keys_to_write", "region access pattern object");

                        uint32_t r_id = reg_val["region_id"].asUInt();
                        uint32_t num_read = reg_val["num_keys_to_read"].asUInt();
                        uint32_t num_write = reg_val["num_keys_to_write"].asUInt();
                        reg_patterns[r_id] = RegionAccessPattern{num_read, num_write};
                    }
                    patterns.push_back(std::make_shared<RegionalTxnTableDataAccessPattern>(
                        table_name, std::move(reg_patterns)
                    ));
                } else {
                    throw std::runtime_error("Unknown access pattern type '" + type + "'");
                }
            }

            TxnCategory category(no_locks_1_lat, read_lat, write_lat, std::move(patterns), is_sent_remotely_pct);
            cat_list.push_back({category, weight});
        }

        return Workload(txn_per_second, std::move(cat_list), std::move(database), min_duration_ms, seed, name, restart_aborted, wrtt_ms);
    }

    static Workload LoadFromJsonFile(const std::string& filepath, uint32_t seed = kDefaultWorkloadSeed) {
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

        std::uniform_real_distribution<double> remote_dist(0.0, 100.0);
        bool is_sent_remotely = remote_dist(rng_) < category.is_sent_remotely_pct;

        Transaction txn(next_txn_id_++, category, {}, {}, start_time, cat_idx, is_sent_remotely);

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

                std::set<Key> read_keys_set(txn.read_keys.begin(), txn.read_keys.end());
                size_t target_read_size = txn.read_keys.size() + global->kNumKeysToRead;
                while (read_keys_set.size() < target_read_size) {
                    Key k{global->kTableName, region_dist(rng_), key_dist(rng_)};
                    if (read_keys_set.insert(k).second) {
                        txn.read_keys.push_back(k);
                    }
                }

                std::set<Key> write_keys_set(txn.write_keys.begin(), txn.write_keys.end());
                size_t target_write_size = txn.write_keys.size() + global->kNumKeysToWrite;
                while (write_keys_set.size() < target_write_size) {
                    Key k{global->kTableName, region_dist(rng_), key_dist(rng_)};
                    if (write_keys_set.insert(k).second) {
                        txn.write_keys.push_back(k);
                    }
                }
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
                std::uniform_int_distribution<uint32_t> key_dist(0, num_keys_per_region - 1);

                for (const auto& [region_id, access] : regional->kRegionAccessPatterns) {
                    std::set<Key> read_keys_set(txn.read_keys.begin(), txn.read_keys.end());
                    size_t target_read_size = txn.read_keys.size() + access.kNumKeysToRead;
                    while (read_keys_set.size() < target_read_size) {
                        Key k{regional->kTableName, region_id, key_dist(rng_)};
                        if (read_keys_set.insert(k).second) {
                            txn.read_keys.push_back(k);
                        }
                    }

                    std::set<Key> write_keys_set(txn.write_keys.begin(), txn.write_keys.end());
                    size_t target_write_size = txn.write_keys.size() + access.kNumKeysToWrite;
                    while (write_keys_set.size() < target_write_size) {
                        Key k{regional->kTableName, region_id, key_dist(rng_)};
                        if (write_keys_set.insert(k).second) {
                            txn.write_keys.push_back(k);
                        }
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

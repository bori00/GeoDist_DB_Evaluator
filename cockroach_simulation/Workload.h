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

struct ClockErrorPattern {
    double value{0.0};
    double prob{1.0};

    ClockErrorPattern() = default;
    ClockErrorPattern(double v, double p) : value(v), prob(p) {}

    bool operator==(const ClockErrorPattern& other) const {
        return value == other.value && prob == other.prob;
    }
};

class Workload {
public:
    std::string name{""};
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};

    // CockroachDB Simulator configuration fields
    double max_clock_offset_ms{500.0};
    double uncertainty_refresh_latency_ms{15.0};
    double local_read_refresh_latency_ms{6.0};
    double remote_read_refresh_latency_ms{200.0};
    double wrtt_ms{200.0};
    double in_region_read_time_ms{0.0};
    double in_region_write_time_ms{0.0};
    double in_region_compute_time_ms{0.0};
    uint32_t seed{42};

    std::vector<ClockErrorPattern> clock_error_distribution{{0.0, 1.0}};

    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;

    Workload(std::string wl_name,
             double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             std::vector<ClockErrorPattern> clock_errors,
             double wrtt_ms = 200.0,
             double max_clock_offset = 500.0,
             double min_duration_ms = 1000.0,
             uint32_t workload_seed = 42,
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          max_clock_offset_ms(max_clock_offset),
          wrtt_ms(wrtt_ms),
          seed(workload_seed),
          clock_error_distribution(std::move(clock_errors)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(workload_seed) {
        init_distribution();
    }

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             std::vector<ClockErrorPattern> clock_errors,
             double wrtt_ms = 200.0,
             double max_clock_offset = 500.0,
             double uncertainty_refresh_latency = 15.0,
             double local_read_refresh_latency = 6.0,
             double remote_read_refresh_latency = 200.0,
             double min_duration_ms = 1000.0,
             uint32_t workload_seed = 42,
             std::string wl_name = "",
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          max_clock_offset_ms(max_clock_offset),
          uncertainty_refresh_latency_ms(uncertainty_refresh_latency),
          local_read_refresh_latency_ms(local_read_refresh_latency),
          remote_read_refresh_latency_ms(remote_read_refresh_latency),
          wrtt_ms(wrtt_ms),
          seed(workload_seed),
          clock_error_distribution(std::move(clock_errors)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(workload_seed) {
        init_distribution();
    }

    static std::vector<ClockErrorPattern> ParseClockErrorDistribution(const Json::Value& root) {
        std::vector<ClockErrorPattern> clock_errors;
        const Json::Value* error_dist_val = nullptr;

        if (root.isMember("environment") && root["environment"].isObject()) {
            return ParseClockErrorDistribution(root["environment"]);
        }

        if (root.isMember("clock_uncertainty_ms_epsilon")) {
            error_dist_val = &root["clock_uncertainty_ms_epsilon"];
        } else if (root.isMember("kClockUncertaintyMsEpsilon")) {
            error_dist_val = &root["kClockUncertaintyMsEpsilon"];
        } else if (root.isMember("clock_error_distribution")) {
            error_dist_val = &root["clock_error_distribution"];
        } else if (root.isMember("clock_error_patterns")) {
            error_dist_val = &root["clock_error_patterns"];
        }

        if (error_dist_val && error_dist_val->isArray()) {
            for (const auto& item : *error_dist_val) {
                if (item.isObject() && item.isMember("value") && item.isMember("prob")) {
                    clock_errors.emplace_back(item["value"].asDouble(), item["prob"].asDouble());
                } else if (item.isArray() && item.size() == 2) {
                    clock_errors.emplace_back(item[0].asDouble(), item[1].asDouble());
                }
            }
        }
        return clock_errors;
    }

    static std::vector<ClockErrorPattern> LoadClockErrorDistributionFromConfigFile(const std::string& config_filepath) {
        std::ifstream file(config_filepath);
        if (!file.is_open()) {
            throw std::runtime_error("Could not open config file: " + config_filepath);
        }
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        if (!Json::parseFromStream(builder, file, &root, &errs)) {
            throw std::runtime_error("Failed to parse config JSON file '" + config_filepath + "': " + errs);
        }
        return ParseClockErrorDistribution(root);
    }

    static Workload FromJson(const Json::Value& root, uint32_t seed = 42, const std::vector<ClockErrorPattern>& custom_clock_errors = {}) {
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
        check_field(root, "wrtt_ms", "workload root JSON");
        check_field(root, "max_clock_offset_ms", "workload root JSON");
        check_field(root, "in_region_read_time_ms", "workload root JSON");
        check_field(root, "in_region_write_time_ms", "workload root JSON");
        check_field(root, "in_region_compute_time_ms", "workload root JSON");
        check_field(root, "tables", "workload root JSON");
        check_field(root, "categories", "workload root JSON");

        double min_duration_ms = root["min_simulation_duration_ms"].asDouble();
        double wrtt_ms = root["wrtt_ms"].asDouble();
        double max_clock_offset = root["max_clock_offset_ms"].asDouble();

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

        std::vector<ClockErrorPattern> clock_errors = ParseClockErrorDistribution(root);
        if (clock_errors.empty() && !custom_clock_errors.empty()) {
            clock_errors = custom_clock_errors;
        }
        if (clock_errors.empty()) {
            clock_errors = {{0.0, 1.0}};
        }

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
            check_field(cat_val, "no_contention_phase_1", "category object");
            check_field(cat_val, "read_timestamp_marked", "category object");
            check_field(cat_val, "write_intent_stored", "category object");
            check_field(cat_val, "no_contention_phase_2", "category object");
            check_field(cat_val, "access_patterns", "category object");

            if (!cat_val.isMember("home_region_id") && !cat_val.isMember("home_region")) {
                throw std::runtime_error("Missing required field 'home_region_id' in category object");
            }

            const auto& hr_val = cat_val.isMember("home_region_id") ? cat_val["home_region_id"] : cat_val["home_region"];
            uint32_t home_region_id = 0;
            bool is_random_home_region = false;

            if (hr_val.isIntegral() || hr_val.isUInt() || hr_val.isInt()) {
                home_region_id = hr_val.asUInt();
            } else if (hr_val.isString()) {
                std::string str_val = hr_val.asString();
                if (str_val == "random" || str_val == "RANDOM") {
                    is_random_home_region = true;
                } else {
                    throw std::runtime_error("Invalid string value for 'home_region_id': '" + str_val + "'. Expected an integer or 'random'");
                }
            } else {
                throw std::runtime_error("Invalid type for 'home_region_id'. Expected an integer or the string 'random'");
            }

            if (!cat_val["access_patterns"].isArray()) {
                throw std::runtime_error("Field 'access_patterns' in category object must be an array");
            }

            double weight = cat_val["weight"].asDouble();
            if (weight <= 0.0) {
                continue;
            }

            double no_contention_phase_1 = cat_val["no_contention_phase_1"].asDouble();
            double read_timestamp_marked = cat_val["read_timestamp_marked"].asDouble();
            double write_intent_stored = cat_val["write_intent_stored"].asDouble();
            double no_contention_phase_2 = cat_val["no_contention_phase_2"].asDouble();

            std::vector<std::shared_ptr<TxnTableDataAccessPattern>> patterns;
            for (const auto& pat_val : cat_val["access_patterns"]) {
                if (!pat_val.isObject()) {
                    throw std::runtime_error("Element in 'access_patterns' array must be an object");
                }
                check_field(pat_val, "type", "access_pattern object");
                check_field(pat_val, "table_name", "access_pattern object");

                std::string type = pat_val["type"].asString();
                std::string table_name = pat_val["table_name"].asString();

                if (type == "global" || type == "Global") {
                    uint32_t num_read = pat_val.isMember("num_keys_to_read") ? pat_val["num_keys_to_read"].asUInt() : 0;
                    uint32_t num_write = pat_val.isMember("num_keys_to_write") ? pat_val["num_keys_to_write"].asUInt() : 0;
                    patterns.push_back(std::make_shared<GlobalTxnTableDataAccessPattern>(
                        table_name, num_read, num_write
                    ));
                } else if (type == "regional" || type == "Regional") {
                    check_field(pat_val, "region_access_patterns", "access_pattern object");
                    const auto& reg_pats_val = pat_val["region_access_patterns"];
                    if (!reg_pats_val.isObject()) {
                        throw std::runtime_error("Field 'region_access_patterns' must be an object");
                    }

                    std::map<uint32_t, RegionAccessPattern> reg_patterns;
                    for (const auto& reg_key : reg_pats_val.getMemberNames()) {
                        uint32_t reg_id = static_cast<uint32_t>(std::stoul(reg_key));
                        const auto& reg_val = reg_pats_val[reg_key];
                        uint32_t num_read = reg_val.isMember("num_keys_to_read") ? reg_val["num_keys_to_read"].asUInt() : 0;
                        uint32_t num_write = reg_val.isMember("num_keys_to_write") ? reg_val["num_keys_to_write"].asUInt() : 0;
                        reg_patterns[reg_id] = RegionAccessPattern{num_read, num_write};
                    }
                    patterns.push_back(std::make_shared<RegionalTxnTableDataAccessPattern>(
                        table_name, std::move(reg_patterns)
                    ));
                } else {
                    throw std::runtime_error("Unknown access pattern type '" + type + "'");
                }
            }

            bool is_read_local = true;
            bool is_write_local = true;

            for (const auto& pat : patterns) {
                if (auto global_pat = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pat)) {
                    if (global_pat->kNumKeysToRead > 0) is_read_local = false;
                    if (global_pat->kNumKeysToWrite > 0) is_write_local = false;
                } else if (auto reg_pat = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pat)) {
                    for (const auto& [r_id, r_acc] : reg_pat->kRegionAccessPatterns) {
                        if (r_id != home_region_id || is_random_home_region) {
                            if (r_acc.kNumKeysToRead > 0) is_read_local = false;
                            if (r_acc.kNumKeysToWrite > 0) is_write_local = false;
                        }
                    }
                }
            }

            double staging_phase_length = (!is_write_local) ? (0.5 * wrtt_ms) : 0.0;

            TxnCategory category(no_contention_phase_1,
                                 read_timestamp_marked,
                                 write_intent_stored,
                                 no_contention_phase_2,
                                 home_region_id,
                                 std::move(patterns),
                                 is_random_home_region,
                                 is_read_local,
                                 is_write_local,
                                 staging_phase_length);
            cat_list.push_back({category, weight});
        }

        Workload wl(name, txn_per_second, std::move(cat_list), std::move(database),
                    std::move(clock_errors), wrtt_ms, max_clock_offset, min_duration_ms, seed, restart_aborted);
        wl.in_region_read_time_ms = root["in_region_read_time_ms"].asDouble();
        wl.in_region_write_time_ms = root["in_region_write_time_ms"].asDouble();
        wl.in_region_compute_time_ms = root["in_region_compute_time_ms"].asDouble();
        return wl;
    }

    static Workload LoadFromJsonFile(const std::string& filepath, uint32_t seed = 42, const std::vector<ClockErrorPattern>& custom_clock_errors = {}) {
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
        return FromJson(root, seed, custom_clock_errors);
    }

    double SampleClockError() const {
        if (clock_error_distribution.empty()) {
            return 0.0;
        }
        size_t idx = clock_error_dist_(rng_);
        return clock_error_distribution[idx].value;
    }

    Transaction GetNextTxn(double start_time) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }

        size_t cat_idx = dist_(rng_);
        auto category = categories[cat_idx].first;

        if (category.is_random_home_region && db.kNumRegions > 0) {
            std::uniform_int_distribution<uint32_t> home_dist(0, db.kNumRegions - 1);
            category.home_region_id = home_dist(rng_);
        }

        std::vector<Key> read_keys;
        std::vector<Key> write_keys;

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

                std::set<Key> read_keys_set(read_keys.begin(), read_keys.end());
                size_t target_read_size = read_keys.size() + global->kNumKeysToRead;
                while (read_keys_set.size() < target_read_size) {
                    Key k{global->kTableName, region_dist(rng_), key_dist(rng_)};
                    if (read_keys_set.insert(k).second) {
                        read_keys.push_back(k);
                    }
                }

                std::set<Key> write_keys_set(write_keys.begin(), write_keys.end());
                size_t target_write_size = write_keys.size() + global->kNumKeysToWrite;
                while (write_keys_set.size() < target_write_size) {
                    Key k{global->kTableName, region_dist(rng_), key_dist(rng_)};
                    if (write_keys_set.insert(k).second) {
                        write_keys.push_back(k);
                    }
                }
            } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
                std::uniform_int_distribution<uint32_t> key_dist(0, num_keys_per_region - 1);

                for (const auto& [region_id, access] : regional->kRegionAccessPatterns) {
                    std::set<Key> read_keys_set(read_keys.begin(), read_keys.end());
                    size_t target_read_size = read_keys.size() + access.kNumKeysToRead;
                    while (read_keys_set.size() < target_read_size) {
                        Key k{regional->kTableName, region_id, key_dist(rng_)};
                        if (read_keys_set.insert(k).second) {
                            read_keys.push_back(k);
                        }
                    }

                    std::set<Key> write_keys_set(write_keys.begin(), write_keys.end());
                    size_t target_write_size = write_keys.size() + access.kNumKeysToWrite;
                    while (write_keys_set.size() < target_write_size) {
                        Key k{regional->kTableName, region_id, key_dist(rng_)};
                        if (write_keys_set.insert(k).second) {
                            write_keys.push_back(k);
                        }
                    }
                }
            }
        }

        double clock_error = SampleClockError();
        double initial_commit_ts = start_time + clock_error;

        return Transaction(next_txn_id_++,
                           category,
                           start_time, // original_start_timestamp
                           start_time, // start_timestamp
                           category.home_region_id,
                           max_clock_offset_ms,
                           cat_idx,
                           std::move(read_keys),
                           std::move(write_keys),
                           1, // attempt_count 1
                           initial_commit_ts);
    }

private:
    mutable std::mt19937 rng_;
    mutable std::discrete_distribution<size_t> dist_;
    mutable std::discrete_distribution<size_t> clock_error_dist_;
    mutable TxnId next_txn_id_{0};

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        if (weights.empty()) {
            weights.push_back(1.0);
        }
        dist_ = std::discrete_distribution<size_t>(weights.begin(), weights.end());

        if (clock_error_distribution.empty()) {
            clock_error_distribution.push_back({0.0, 1.0});
        }
        std::vector<double> error_weights;
        double prob_sum = 0.0;
        for (const auto& ep : clock_error_distribution) {
            error_weights.push_back(ep.prob);
            prob_sum += ep.prob;
        }
        if (std::abs(prob_sum - 1.0) > 1e-6) {
            throw std::invalid_argument("Probabilities in clock_error_distribution must sum up to 1.0");
        }
        clock_error_dist_ = std::discrete_distribution<size_t>(error_weights.begin(), error_weights.end());
    }
};

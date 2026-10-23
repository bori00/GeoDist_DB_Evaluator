#pragma once

#include <cstdint>
#include <fstream>
#include <json/json.h>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "Database.h"
#include "simulations/core/workload/Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "simulations/core/workload/TxnTableDataAccessPattern.h"
#include "simulations/core/workload/KeyGenerator.h"
#include "simulations/core/workload/TxnStreams.h"
#include "simulations/core/clocks/ClockSampleTrace.h"

// Fixed default RNG seed so that repeated runs of the same workload produce
// identical results. Must stay in sync with the other simulators' defaults.
constexpr uint32_t kDefaultWorkloadSeed = 42;
/// Seed offset of the client-region generator, kept apart from the key stream so that adding it
/// did not change which keys any transaction accesses.
constexpr uint32_t kClientRegionSeedOffset = 0x9E3779B9u;
/// The region the single database runs in; clients elsewhere are remote.
constexpr uint32_t kDbRegionId = 0;

class Workload {
public:
    std::string name{""};
    /// Total request rate, over both streams if RO is a separate one (sim_core::TxnStreams).
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};
    double kWRTTMs{0.0};
    double read_time_ms{0.0};
    double write_time_ms{0.0};
    double compute_time_ms{0.0};
    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;

    Workload(double txn_per_second,
                std::vector<std::pair<TxnCategory, double>> categories,
                Database database,
                double wrtt_ms = 0.0,
                double read_time = 0.0,
                double write_time = 0.0,
                double compute_time = 0.0,
                double min_duration_ms = 1000.0,
                uint32_t seed = kDefaultWorkloadSeed,
                std::string wl_name = "",
                bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          read_time_ms(read_time),
          write_time_ms(write_time),
          compute_time_ms(compute_time),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed),
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset),
          client_rng_(seed ^ kClientRegionSeedOffset) {
        init_distribution();
    }

    Workload(std::string wl_name,
                double txn_per_second,
                std::vector<std::pair<TxnCategory, double>> categories,
                Database database,
                double wrtt_ms = 0.0,
                double read_time = 0.0,
                double write_time = 0.0,
                double compute_time = 0.0,
                double min_duration_ms = 1000.0,
                uint32_t seed = kDefaultWorkloadSeed,
                bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          read_time_ms(read_time),
          write_time_ms(write_time),
          compute_time_ms(compute_time),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed),
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset),
          client_rng_(seed ^ kClientRegionSeedOffset) {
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

        double min_duration_ms = root["min_simulation_duration_ms"].asDouble();

        if (!root.isMember("wrtt_ms") && !root.isMember("kWRTTMs")) {
            throw std::runtime_error("Missing required field 'wrtt_ms' in workload root JSON");
        }
        double wrtt_ms = root.isMember("wrtt_ms") ? root["wrtt_ms"].asDouble() : root["kWRTTMs"].asDouble();

        double read_time_ms = root.isMember("read_time_ms") ? root["read_time_ms"].asDouble() : 0.0;
        double write_time_ms = root.isMember("write_time_ms") ? root["write_time_ms"].asDouble() : 0.0;
        double compute_time_ms = root.isMember("compute_time_ms") ? root["compute_time_ms"].asDouble() : 0.0;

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

        check_field(root, "max_attempts_in_db", "workload root JSON");
        uint32_t max_attempts_in_db = root["max_attempts_in_db"].asUInt();
        Database database(num_regions, max_attempts_in_db, std::move(tables_map));

        std::vector<std::pair<TxnCategory, double>> cat_list;
        for (const auto& cat_val : root["categories"]) {
            if (!cat_val.isObject()) {
                throw std::runtime_error("Element in 'categories' array must be an object");
            }
            check_field(cat_val, "weight", "category object");
            check_field(cat_val, "access_patterns", "category object");

            if (!cat_val["access_patterns"].isArray()) {
                throw std::runtime_error("Field 'access_patterns' in category object must be an array");
            }

            double weight = cat_val["weight"].asDouble();
            if (weight <= 0.0) {
                continue;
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

            TxnCategory category(std::move(patterns));
            cat_list.push_back({category, weight});
        }

        Workload wl(txn_per_second, std::move(cat_list), std::move(database), wrtt_ms, read_time_ms, write_time_ms, compute_time_ms, min_duration_ms, seed, name, restart_aborted);
        wl.InitStreams(root.isMember("ro_txn_per_second")
                           ? std::optional<double>(root["ro_txn_per_second"].asDouble())
                           : std::nullopt);
        return wl;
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

    /// Disk read time of @p txn; 0 if it reads nothing.
    double ReadTimeMs(const Transaction& txn) const { return ReadTimeMs(!txn.read_keys.empty()); }

    /// Disk write time of @p txn; 0 if it writes nothing.
    double WriteTimeMs(const Transaction& txn) const { return WriteTimeMs(!txn.write_keys.empty()); }

    /// The next txn of the RW stream: every category, unless there is a separate RO stream.
    Transaction GetNextTxn(double start_time = 0.0) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }
        return MakeTxn(streams_.NextRwCategory(rng_), start_time, next_txn_id_, rng_);
    }

    /// The next txn of the separate RO stream, drawn from a generator of its own.
    Transaction GetNextRoTxn(double start_time) const {
        return MakeTxn(streams_.NextRoCategory(ro_rng_), start_time, next_ro_txn_id_, ro_rng_);
    }

    const sim_core::TxnStreams& streams() const { return streams_; }

    /// One-way trip between @p txn's client and the database: 0 for a client in the database's
    /// region, half a WRTT otherwise.
    double ClientOneWayMs(const Transaction& txn) const {
        return txn.client_region_id == kDbRegionId ? 0.0 : kWRTTMs / 2.0;
    }

    /// SSI reads no clock, so there is nothing to trace; both exist for the batch runner.
    void EnableClockSampleTrace() {}
    const sim_core::ClockSampleTracePtr& clock_sample_trace() const { return no_clock_trace_; }

private:
    const sim_core::ClockSampleTracePtr no_clock_trace_;
    mutable std::mt19937 rng_;
    sim_core::TxnStreams streams_;
    mutable TxnId next_txn_id_{1};
    // The separate RO stream's generator.
    mutable std::mt19937 ro_rng_;
    mutable TxnId next_ro_txn_id_{sim_core::kRoStreamTxnIdBase};
    // Client regions, uniform over the workload's regions.
    mutable std::mt19937 client_rng_;

    Transaction MakeTxn(size_t cat_idx, double start_time, TxnId& next_id, std::mt19937& rng) const {
        const auto& category = categories[cat_idx].first;

        auto keys = sim_core::GenerateKeys(category.table_data_access_patterns, db, rng);

        uint32_t client_region = kDbRegionId;
        if (db.kNumRegions > 1) {
            std::uniform_int_distribution<uint32_t> region_dist(0, db.kNumRegions - 1);
            client_region = region_dist(client_rng_);
        }
        return Transaction(next_id++, category, std::move(keys.read_keys),
                           std::move(keys.write_keys), start_time, cat_idx, -1.0, client_region);
    }

    /// Splits off the RO categories as a stream of their own when there are RW ones too, then
    /// makes kTxnPerSecond the total and every weight a fraction of it.
    void InitStreams(std::optional<double> ro_txn_per_second) {
        std::vector<bool> is_ro;
        std::vector<double> weights;
        for (const auto& [category, weight] : categories) {
            is_ro.push_back(!category.HasWrites());
            weights.push_back(weight);
        }
        streams_ = sim_core::TxnStreams::FromWorkload(is_ro, weights, kTxnPerSecond,
                                                       ro_txn_per_second, name);
        kTxnPerSecond = streams_.TotalTxnPerSecond();
        for (size_t i = 0; i < categories.size(); ++i) {
            categories[i].second = streams_.TotalWeights()[i];
        }
    }

    /// No disk read for a write-only txn, no disk write for a read-only one.
    double ReadTimeMs(bool has_reads) const { return has_reads ? read_time_ms : 0.0; }
    double WriteTimeMs(bool has_writes) const { return has_writes ? write_time_ms : 0.0; }

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        streams_ = sim_core::TxnStreams::Single(weights, kTxnPerSecond);
    }
};

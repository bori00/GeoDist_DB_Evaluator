#pragma once

#include <cstdint>
#include <algorithm>
#include <fstream>
#include <json/json.h>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "simulations/core/workload/TxnTableDataAccessPattern.h"
#include "simulations/core/workload/HomeRegion.h"
#include "simulations/core/workload/KeyGenerator.h"
#include "simulations/core/workload/TxnStreams.h"
#include "simulations/core/clocks/ClockSampleTrace.h"
#include "simulations/core/clocks/SyncedClock.h"

// Fixed default RNG seed so that repeated runs of the same workload produce
// identical results. Must stay in sync with the other simulators' defaults.
constexpr uint32_t kDefaultWorkloadSeed = 42;

/// Locking clause applied to every read.
enum class SelectMode {
    kNone,
    /// SELECT ... FOR KEY SHARE: the adjudicators also abort a transaction whose read keys were
    /// committed after its snapshot (DSQL paper §5.5).
    kForKeyShare,
};

/// Parses the workload's "select_mode": "none" or "FOR_KEY_SHARE".
/// @throws std::runtime_error on any other value.
inline SelectMode ParseSelectMode(const std::string& mode) {
    if (mode == "none") return SelectMode::kNone;
    if (mode == "FOR_KEY_SHARE") return SelectMode::kForKeyShare;
    throw std::runtime_error("Unknown select_mode '" + mode + "'");
}

class Workload {
public:
    std::string name{""};
    /// Total request rate, over both streams if RO is a separate one (sim_core::TxnStreams).
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms;
    bool restart_aborted_txns{false};
    SelectMode select_mode{SelectMode::kNone};
    double kWRTTMs;
    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;
    /// Per-region clock from the environment; never null. Shared with the AdjudicatorSystem,
    /// which reads it for the read stall.
    std::shared_ptr<const sim_core::SyncedClock> clock;

    /// @throws std::invalid_argument unless @p env is a pair of sawtooths with, if any, one sync
    ///         offset per region.
    Workload(double txn_per_second,
                 std::vector<std::pair<TxnCategory, double>> categories,
                 Database database,
                 double wrtt_ms,
                 double min_duration_ms,
                 const sim_core::Environment& env,
                 uint32_t seed = kDefaultWorkloadSeed,
                 std::string wl_name = "",
                 bool restart_aborted = false,
                 SelectMode select_mode_of_reads = SelectMode::kNone)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          select_mode(select_mode_of_reads),
          kWRTTMs(wrtt_ms),
          categories(std::move(categories)),
          db(std::move(database)),
          clock(sim_core::MakeSawtoothClock(env, seed, db.kNumRegions, "DSQL")),
          rng_(seed),
          home_region_rng_(seed ^ 0x85EBCA6Bu),
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset),
          ro_home_region_rng_(seed ^ sim_core::kRoStreamHomeRegionSeedOffset) {
        init_distribution();
    }

    Workload(std::string wl_name,
                 double txn_per_second,
                 std::vector<std::pair<TxnCategory, double>> categories,
                 Database database,
                 double wrtt_ms,
                 double min_duration_ms,
                 const sim_core::Environment& env,
                 uint32_t seed = kDefaultWorkloadSeed,
                 bool restart_aborted = false,
                 SelectMode select_mode_of_reads = SelectMode::kNone)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          select_mode(select_mode_of_reads),
          kWRTTMs(wrtt_ms),
          categories(std::move(categories)),
          db(std::move(database)),
          clock(sim_core::MakeSawtoothClock(env, seed, db.kNumRegions, "DSQL")),
          rng_(seed),
          home_region_rng_(seed ^ 0x85EBCA6Bu),
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset),
          ro_home_region_rng_(seed ^ sim_core::kRoStreamHomeRegionSeedOffset) {
        init_distribution();
    }

    static Workload FromJson(const Json::Value& root, const sim_core::Environment& env,
                             uint32_t seed = kDefaultWorkloadSeed) {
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
        std::cout << "Init min simulation duration " << min_duration_ms << std::endl;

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
        if (root.isMember("select_all_for_update")) {
            throw std::runtime_error("'select_all_for_update' was replaced by 'select_mode'");
        }
        SelectMode select_mode = ParseSelectMode(root.get("select_mode", "none").asString());
        double wrtt_ms = 0.0;
        if (root.isMember("kWRTTMs")) {
            wrtt_ms = root["kWRTTMs"].asDouble();
        } else if (root.isMember("w_rtt_ms")) {
            wrtt_ms = root["w_rtt_ms"].asDouble();
        } else if (root.isMember("wrtt_ms")) {
            wrtt_ms = root["wrtt_ms"].asDouble();
        } else {
            check_field(root, "kWRTTMs", "workload root JSON");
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
            check_field(cat_val, "pre_commit_decide_latency_ms", "category object");
            check_field(cat_val, "post_commit_latency_ms", "category object");
            check_field(cat_val, "post_abort_latency_ms", "category object");
            check_field(cat_val, "access_patterns", "category object");

            if (!cat_val["access_patterns"].isArray()) {
                throw std::runtime_error("Field 'access_patterns' in category object must be an array");
            }

            double weight = cat_val["weight"].asDouble();
            if (weight <= 0.0) {
                continue;
            }
            double pre_commit_decide_lat = cat_val["pre_commit_decide_latency_ms"].asDouble();
            double post_commit_lat = cat_val["post_commit_latency_ms"].asDouble();
            double post_abort_lat = cat_val["post_abort_latency_ms"].asDouble();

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

            TxnCategory category(pre_commit_decide_lat, post_commit_lat, post_abort_lat, std::move(patterns));
            cat_list.push_back({category, weight});
        }

        Workload wl(txn_per_second, std::move(cat_list), std::move(database), wrtt_ms,
                    min_duration_ms, env, seed, name, restart_aborted, select_mode);
        wl.InitStreams(root.isMember("ro_txn_per_second")
                           ? std::optional<double>(root["ro_txn_per_second"].asDouble())
                           : std::nullopt);
        return wl;
    }

    /// @throws std::invalid_argument unless @p env is a pair of sawtooths with, if any, one sync
    ///         offset per region.
    static Workload LoadFromJsonFile(const std::string& filepath, const sim_core::Environment& env,
                                     uint32_t seed = kDefaultWorkloadSeed) {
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
        return FromJson(root, env, seed);
    }

    /// The next txn of the RW stream: every category, unless there is a separate RO stream.
    Transaction GetNextTxn(double start_time = 0.0) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }
        return MakeTxn(streams_.NextRwCategory(rng_), start_time, next_txn_id_, rng_, home_region_rng_);
    }

    /// The next txn of the separate RO stream, drawn from generators of its own.
    Transaction GetNextRoTxn(double start_time) const {
        return MakeTxn(streams_.NextRoCategory(ro_rng_), start_time, next_ro_txn_id_, ro_rng_,
                       ro_home_region_rng_);
    }

    const sim_core::TxnStreams& streams() const { return streams_; }

    /// The next attempt of @p aborted, starting at @p now_ms from the same home region at a fresh
    /// read timestamp.
    Transaction CreateRetryTxn(const Transaction& aborted, double now_ms) const {
        return Transaction(aborted.txn_id, aborted.category, aborted.read_keys, aborted.write_keys,
                           now_ms, aborted.category_index, aborted.original_start_time_ms,
                           aborted.home_region_id, ReadTimestampMs(aborted.home_region_id, now_ms),
                           aborted.attempt_count + 1);
    }

    /// T_read of a transaction starting in @p home_region_id at @p start_ms: that region's
    /// latest (PR_dsql_clocks.md §2, point 1).
    double ReadTimestampMs(uint32_t home_region_id, double start_ms) const {
        sim_core::ClockReading reading = clock->At(home_region_id, start_ms);
        if (clock_trace_) {
            clock_trace_->Record(uncertainty_series_, home_region_id, start_ms, reading.uncertainty_ms);
            clock_trace_->Record(error_series_, home_region_id, start_ms, reading.error_ms);
        }
        return reading.Latest();
    }

    /// Starts logging the clock's uncertainty and error at each read timestamp, for the
    /// clock-sample plot. Call before the simulator is constructed: it takes the workload by
    /// value, and that copy shares the log.
    void EnableClockSampleTrace() {
        clock_trace_ = std::make_shared<sim_core::ClockSampleTrace>();
        uncertainty_series_ = clock_trace_->AddSeries("Clock uncertainty (ms)");
        error_series_ = clock_trace_->AddSeries("Clock error (ms)");
    }

    /// Null unless EnableClockSampleTrace() was called.
    const sim_core::ClockSampleTracePtr& clock_sample_trace() const { return clock_trace_; }

private:
    Transaction MakeTxn(size_t cat_idx, double start_time, TxnId& next_id, std::mt19937& rng,
                        std::mt19937& home_rng) const {
        const auto& category = categories[cat_idx].first;

        auto keys = sim_core::GenerateKeys(category.table_data_access_patterns, db, rng);

        // Its own stream: homing a transaction must not shift the key and category draws of every
        // transaction after it.
        uint32_t home_region = sim_core::DeriveHomeRegion(keys.read_keys, keys.write_keys,
                                                          db.kNumRegions, home_rng);

        return Transaction(next_id++, category, std::move(keys.read_keys),
                           std::move(keys.write_keys), start_time, cat_idx, start_time,
                           home_region, ReadTimestampMs(home_region, start_time), /*attempt=*/1);
    }

    /// Splits off the RO categories as a stream of their own when there are RW ones too, then
    /// makes kTxnPerSecond the total and every weight a fraction of it.
    void InitStreams(std::optional<double> ro_txn_per_second) {
        std::vector<bool> is_ro;
        std::vector<double> weights;
        for (const auto& [category, weight] : categories) {
            is_ro.push_back(CountKeys(category.table_data_access_patterns, /*reads=*/false) == 0);
            weights.push_back(weight);
        }
        streams_ = sim_core::TxnStreams::FromWorkload(is_ro, weights, kTxnPerSecond,
                                                       ro_txn_per_second, name);
        kTxnPerSecond = streams_.TotalTxnPerSecond();
        for (size_t i = 0; i < categories.size(); ++i) {
            categories[i].second = streams_.TotalWeights()[i];
        }
    }

    /// Shared with every copy of this workload, so the simulator's copy logs into it too.
    sim_core::ClockSampleTracePtr clock_trace_;
    uint32_t uncertainty_series_{0};
    uint32_t error_series_{0};

    mutable std::mt19937 rng_;
    /// Independent of rng_, so homing a transaction cannot perturb key generation.
    mutable std::mt19937 home_region_rng_;
    sim_core::TxnStreams streams_;
    mutable TxnId next_txn_id_{1};
    // The separate RO stream's generators.
    mutable std::mt19937 ro_rng_;
    mutable std::mt19937 ro_home_region_rng_;
    mutable TxnId next_ro_txn_id_{sim_core::kRoStreamTxnIdBase};

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        streams_ = sim_core::TxnStreams::Single(weights, kTxnPerSecond);
    }
};

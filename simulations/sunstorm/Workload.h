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
#include "simulations/core/workload/Database.h"
#include "simulations/core/workload/Key.h"
#include "Transaction.h"
#include "TxnCategory.h"
#include "simulations/core/workload/TxnTableDataAccessPattern.h"
#include "simulations/core/workload/KeyGenerator.h"
#include "simulations/core/workload/TxnStreams.h"
#include "simulations/core/workload/HomeRegion.h"
#include "simulations/core/clocks/ClockSampleTrace.h"

constexpr uint32_t kDefaultWorkloadSeed = sim_core::kDefaultWorkloadSeed;

class Workload {
public:
    std::string name{""};
    /// Total request rate, over both streams if RO is a separate one (sim_core::TxnStreams).
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};
    double kWRTTMs{0.0};
    /// True: a txn's PREPARED state is replicated across regions, which takes 1 WRTT, before it
    /// can commit. False: no replication delay.
    bool multi_region_replication{false};
    /// The same for read-only txns; defaults to multi_region_replication.
    bool ro_multi_region_replication{false};
    /// True: a txn stalls before its snapshot while its home region knows of a PREPARED writer on
    /// any of its read keys (Sunstorm_MRR_Opt_Plan.md). Requires multi_region_replication.
    bool mrr_stall_snapshot_on_prepared{false};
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
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset) {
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
          ro_rng_(seed ^ sim_core::kRoStreamSeedOffset) {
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

        double read_time_ms = root.isMember("read_time_ms") ? root["read_time_ms"].asDouble() : 0.0;
        double write_time_ms = root.isMember("write_time_ms") ? root["write_time_ms"].asDouble() : 0.0;
        double compute_time_ms = root.isMember("compute_time_ms") ? root["compute_time_ms"].asDouble() : 0.0;

        double wrtt_ms = 0.0;
        if (root.isMember("WRTT_ms")) {
            wrtt_ms = root["WRTT_ms"].asDouble();
        } else if (root.isMember("WRTTMs")) {
            wrtt_ms = root["WRTTMs"].asDouble();
        } else if (root.isMember("kWRTTMs")) {
            wrtt_ms = root["kWRTTMs"].asDouble();
        }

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
        const bool multi_region_replication = root.get("multi_region_replication", false).asBool();
        const bool ro_multi_region_replication =
            root.get("ro_multi_region_replication", multi_region_replication).asBool();
        const bool mrr_stall_snapshot_on_prepared =
            root.get("mrr_stall_snapshot_on_prepared", false).asBool();
        if (mrr_stall_snapshot_on_prepared && !multi_region_replication) {
            throw std::runtime_error("'mrr_stall_snapshot_on_prepared' requires 'multi_region_replication'");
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
            check_field(cat_val, "access_patterns", "category object");

            const sim_core::HomeRegion home_region = sim_core::ParseHomeRegion(cat_val);
            const uint32_t home_region_id = home_region.region_id;
            const bool is_random_home_region = home_region.is_random;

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

            TxnCategory category(home_region_id, std::move(patterns), is_random_home_region, wrtt_ms,
                                 multi_region_replication);
            cat_list.push_back({category, weight});
        }

        Workload wl(txn_per_second, std::move(cat_list), std::move(database), wrtt_ms, read_time_ms, write_time_ms, compute_time_ms, min_duration_ms, seed, name, restart_aborted);
        wl.multi_region_replication = multi_region_replication;
        wl.ro_multi_region_replication = ro_multi_region_replication;
        wl.mrr_stall_snapshot_on_prepared = mrr_stall_snapshot_on_prepared;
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

    /// Disk read time of @p txn; 0 if it reads nothing and is single-region.
    double ReadTimeMs(const Transaction& txn) const {
        return ReadTimeMs(!txn.read_keys.empty(), txn.is_multi_region);
    }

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

    /// Sunstorm reads no clock, so there is nothing to trace; both exist for the batch runner.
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

    Transaction MakeTxn(size_t cat_idx, double start_time, TxnId& next_id, std::mt19937& rng) const {
        TxnCategory category = categories[cat_idx].first;
        if (category.is_random_home_region && db.kNumRegions > 0) {
            std::uniform_int_distribution<uint32_t> hr_dist(0, db.kNumRegions - 1);
            category.home_region_id = hr_dist(rng);
        }

        auto keys = sim_core::GenerateKeys(category.table_data_access_patterns, db, rng);

        return Transaction(next_id++, category, std::move(keys.read_keys),
                           std::move(keys.write_keys), start_time, cat_idx, db.kNumRegions);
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

    /// Disk read time, unless the txn reads nothing and is single-region: a multi-region txn still
    /// reads to take its snapshot in every region.
    double ReadTimeMs(bool has_reads, bool is_multi_region) const {
        return (has_reads || is_multi_region) ? read_time_ms : 0.0;
    }

    /// Disk write time, unless the txn writes nothing.
    double WriteTimeMs(bool has_writes) const { return has_writes ? write_time_ms : 0.0; }

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        streams_ = sim_core::TxnStreams::Single(weights, kTxnPerSecond);
    }
};

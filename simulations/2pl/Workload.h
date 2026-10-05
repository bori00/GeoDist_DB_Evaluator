#pragma once

#include <cstdint>
#include <format>
#include <fstream>
#include <json/json.h>
#include <memory>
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
#include "simulations/core/clocks/ClockSampleTrace.h"
#include "simulations/core/clocks/Environment.h"
#include "simulations/core/clocks/SyncedClock.h"
#include "simulations/core/workload/HomeRegion.h"

// Fixed default RNG seed so that repeated runs of the same workload produce
// identical results. Must stay in sync with the other simulators' defaults.
constexpr uint32_t kDefaultWorkloadSeed = 42;

/// RO txns of a separate RO stream get ids from here up, so RW ids match an RO-free run.
constexpr TxnId kRoStreamTxnIdBase = TxnId{1} << 62;

class Workload {
public:
    std::string name{""};
    /// Total request rate. With a separate RO stream: RW rate + ro_txn_per_second.
    double kTxnPerSecond{1.0};
    /// Rate of the RW stream (every category, if there is no separate RO stream).
    double rw_txn_per_second{1.0};
    /// Rate of the separate RO stream; 0 if there is none.
    double ro_txn_per_second{0.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};
    double kWRTTMs{0.0};
    /// False: a txn holding all its locks cannot be wounded. True: the old always-wound rule.
    bool allow_wound_after_prepare{false};
    // Clock settings for the run, supplied per batch from the --environment file rather than
    // from the workload JSON. Spanner's part is environment.clock_uncertainty_ms_epsilon;
    // parsed and carried here, not consumed by the simulator yet.
    sim_core::Environment environment;
    /// Weights are fractions of kTxnPerSecond.
    std::vector<std::pair<TxnCategory, double>> categories;
    /// Each category's position in the workload file, which results report it under. Categories
    /// with zero weight are not loaded, so this keeps txn_index stable across workloads.
    std::vector<size_t> category_file_indices;
    Database db;
    /// Disk read and compute time of a read-only txn; read from the JSON only when there are RO
    /// categories.
    double read_time_ms{0.0};
    double compute_time_ms{0.0};
    /// TrueTime per region; never null. Commit wait reads only its uncertainty. RO tracking
    /// (s_read, s_prepare, min_next_ts) reads the full clock, which needs sawtooth error and
    /// uncertainty -- so only workloads with RO categories require that.
    std::shared_ptr<const sim_core::SyncedClock> clock;

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double min_duration_ms = 1000.0,
             uint32_t seed = kDefaultWorkloadSeed,
             std::string wl_name = "",
             bool restart_aborted = false,
             double wrtt_ms = 0.0,
             sim_core::Environment env = {})
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          rw_txn_per_second(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          environment(std::move(env)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed),
          home_region_rng_(seed ^ 0x85EBCA6Bu),
          ro_rng_(seed ^ 0xC2B2AE35u),
          ro_home_region_rng_(seed ^ 0x27D4EB2Fu) {
        init_distribution();
        init_clock(seed);
    }

    Workload(std::string wl_name,
             double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             double min_duration_ms = 1000.0,
             uint32_t seed = kDefaultWorkloadSeed,
             bool restart_aborted = false,
             double wrtt_ms = 0.0,
             sim_core::Environment env = {})
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          rw_txn_per_second(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          kWRTTMs(wrtt_ms),
          environment(std::move(env)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(seed),
          home_region_rng_(seed ^ 0x85EBCA6Bu),
          ro_rng_(seed ^ 0xC2B2AE35u),
          ro_home_region_rng_(seed ^ 0x27D4EB2Fu) {
        init_distribution();
        init_clock(seed);
    }

    static Workload FromJson(const Json::Value& root, uint32_t seed = kDefaultWorkloadSeed,
                             sim_core::Environment env = {}) {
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
        std::vector<size_t> file_indices;
        size_t file_index = 0;
        for (const auto& cat_val : root["categories"]) {
            const size_t this_file_index = file_index++;
            if (!cat_val.isObject()) {
                throw std::runtime_error("Element in 'categories' array must be an object");
            }
            check_field(cat_val, "weight", "category object");
            check_field(cat_val, "no_locks_1_latency_ms", "category object");
            check_field(cat_val, "read_only_locks_latency_ms", "category object");
            check_field(cat_val, "read_write_locks_latency_ms", "category object");
            check_field(cat_val, "min_time_since_t_latest_ms", "category object");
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
            double min_time_since_t_latest = cat_val["min_time_since_t_latest_ms"].asDouble();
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

            TxnCategory category(no_locks_1_lat, read_lat, write_lat, std::move(patterns),
                                 is_sent_remotely_pct, min_time_since_t_latest);
            cat_list.push_back({category, weight});
            file_indices.push_back(this_file_index);
        }

        Workload wl(txn_per_second, std::move(cat_list), std::move(database), min_duration_ms, seed, name, restart_aborted, wrtt_ms, std::move(env));
        wl.allow_wound_after_prepare = root.get("allow_wound_after_prepare", false).asBool();
        wl.category_file_indices = std::move(file_indices);
        if (root.isMember("ro_txn_per_second")) {
            wl.SeparateRoStream(txn_per_second, root["ro_txn_per_second"].asDouble());
        } else {
            wl.SplitFoldedRoStream();
        }
        if (wl.HasROCategories()) {
            check_field(root, "read_time_ms", "workload root JSON with read-only categories");
            check_field(root, "compute_time_ms", "workload root JSON with read-only categories");
            wl.read_time_ms = root["read_time_ms"].asDouble();
            wl.compute_time_ms = root["compute_time_ms"].asDouble();
        }
        return wl;
    }

    /// @param env Clock settings for the run. Required: a Workload loaded for simulation must
    ///            always state them, so they cannot be silently defaulted here.
    static Workload LoadFromJsonFile(const std::string& filepath, sim_core::Environment env,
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
        return FromJson(root, seed, std::move(env));
    }

    /// The next txn of the RW stream: every category, unless there is a separate RO stream.
    Transaction GetNextTxn(double start_time = 0.0) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }
        size_t cat_idx = dist_(rng_);
        if (HasSeparateRoStream()) cat_idx = rw_category_indices_[cat_idx];
        return MakeTxn(cat_idx, start_time, next_txn_id_, rng_, home_region_rng_);
    }

    /// The next txn of the separate RO stream. It draws from generators of its own, so the RW
    /// stream is exactly what it would be without it.
    Transaction GetNextRoTxn(double start_time) const {
        if (!HasSeparateRoStream()) {
            throw std::logic_error("Workload '" + name + "' has no separate RO stream");
        }
        size_t cat_idx = ro_category_indices_[ro_dist_(ro_rng_)];
        return MakeTxn(cat_idx, start_time, next_ro_txn_id_, ro_rng_, ro_home_region_rng_);
    }

    bool HasSeparateRoStream() const { return ro_txn_per_second > 0.0; }

    /**
     * @brief Commit wait still owed at commit time, for one transaction.
     *
     * Spanner must wait until the chosen timestamp is verifiably in the past, i.e. for the whole
     * 2*epsilon uncertainty window. Part of that window has already elapsed by the time the
     * coordinator decides to commit -- min_time_since_t_latest_ms, exported per category by the
     * analytical model -- so only the remainder is still owed.
     */
    double SampleCommitWaitPenaltyMs(const TxnCategory& category, uint32_t region_id,
                                     double now_ms) const {
        double epsilon = SampleClockUncertaintyMs(region_id, now_ms);
        return std::max(0.0, 2.0 * epsilon - category.min_time_since_t_latest_ms);
    }

    /// Starts logging every epsilon this workload samples, for the clock-sample plot.
    /// Call before the simulator is constructed: the simulator's copy shares the log.
    void EnableClockSampleTrace() {
        clock_trace_ = std::make_shared<sim_core::ClockSampleTrace>();
    }

    /// Null unless EnableClockSampleTrace() was called.
    const sim_core::ClockSampleTracePtr& clock_sample_trace() const { return clock_trace_; }

    bool HasROCategories() const {
        for (const auto& [cat, weight] : categories) {
            if (cat.IsRO()) return true;
        }
        return false;
    }

private:
    Transaction MakeTxn(size_t cat_idx, double start_time, TxnId& next_id, std::mt19937& rng,
                        std::mt19937& home_rng) const {
        const auto& category = categories[cat_idx].first;

        std::uniform_real_distribution<double> remote_dist(0.0, 100.0);
        bool is_sent_remotely = remote_dist(rng) < category.is_sent_remotely_pct;

        auto keys = sim_core::GenerateKeys(category.table_data_access_patterns, db, rng);

        // Its own stream, like the clock uncertainty one: homing a transaction must not shift the
        // key and category draws of every transaction after it.
        uint32_t home_region = sim_core::DeriveHomeRegion(keys.read_keys, keys.write_keys,
                                                          db.kNumRegions, home_rng);

        // An RO txn never commits, so it owes no commit wait and draws no epsilon.
        double commit_wait = category.IsRO() ? 0.0
                                             : SampleCommitWaitPenaltyMs(category, home_region, start_time);
        return Transaction(next_id++, category, std::move(keys.read_keys),
                           std::move(keys.write_keys), start_time, cat_idx, is_sent_remotely,
                           home_region, commit_wait);
    }

    /**
     * Moves the RO categories into a stream of their own at @p ro_tps, the RW ones staying at
     * @p rw_tps. Each stream's distribution is built from its weights as given, so when those are
     * the RO-free workload's (ro_txn_per_second format) the RW draws match an RO-free run exactly.
     * Afterwards kTxnPerSecond is the total and each weight a fraction of it.
     * @throws std::invalid_argument unless both streams have categories.
     */
    void SeparateRoStream(double rw_tps, double ro_tps) {
        if (ro_tps <= 0.0) return;
        std::vector<double> rw_weights, ro_weights;
        for (size_t i = 0; i < categories.size(); ++i) {
            if (categories[i].first.IsRO()) {
                ro_category_indices_.push_back(i);
                ro_weights.push_back(categories[i].second);
            } else {
                rw_category_indices_.push_back(i);
                rw_weights.push_back(categories[i].second);
            }
        }
        if (rw_weights.empty() || ro_weights.empty()) {
            throw std::invalid_argument("Workload '" + name + "': ro_txn_per_second needs both "
                                        "read-only and read-write categories");
        }
        dist_ = std::discrete_distribution<size_t>(rw_weights.begin(), rw_weights.end());
        ro_dist_ = std::discrete_distribution<size_t>(ro_weights.begin(), ro_weights.end());

        rw_txn_per_second = rw_tps;
        ro_txn_per_second = ro_tps;
        kTxnPerSecond = rw_tps + ro_tps;
        double rw_sum = 0.0, ro_sum = 0.0;
        for (double w : rw_weights) rw_sum += w;
        for (double w : ro_weights) ro_sum += w;
        for (auto& [category, weight] : categories) {
            weight *= category.IsRO() ? ro_tps / (ro_sum * kTxnPerSecond)
                                      : rw_txn_per_second / (rw_sum * kTxnPerSecond);
        }
    }

    /**
     * A workload mixing RO and RW categories without ro_txn_per_second: txn_per_second is the
     * total and the weights fractions of it. Each stream gets its share of the rate, rounded to
     * 12 significant digits so that e.g. 150 * 2/3 gives the RO-free workload's 100 exactly
     * rather than one ulp off, which would shift every RW arrival. The RW categories' relative
     * weights are rescaled in the file, so draws match the RO-free run only as far as that
     * rescaling round-trips; ro_txn_per_second makes it exact.
     */
    void SplitFoldedRoStream() {
        double rw_sum = 0.0, ro_sum = 0.0;
        for (const auto& [category, weight] : categories) {
            (category.IsRO() ? ro_sum : rw_sum) += weight;
        }
        if (rw_sum <= 0.0 || ro_sum <= 0.0) return;
        auto round12 = [](double x) { return std::stod(std::format("{:.12g}", x)); };
        const double total = kTxnPerSecond;
        SeparateRoStream(round12(total * rw_sum / (rw_sum + ro_sum)),
                         round12(total * ro_sum / (rw_sum + ro_sum)));
    }

    /**
     * @brief The epsilon in force in @p region_id at @p now_ms.
     *
     * Drawn from the clock's own generator rather than rng_: drawing from the shared stream would
     * shift every subsequent key and category draw, changing results that have nothing to do with
     * clocks. The sawtooth form draws nothing at all.
     */
    double SampleClockUncertaintyMs(uint32_t region_id, double now_ms) const {
        if (environment.clock_uncertainty_ms_epsilon.empty()) {
            throw std::runtime_error("Workload '" + name + "' has no clock uncertainty distribution");
        }
        double epsilon = clock->UncertaintyAt(region_id, now_ms);
        if (clock_trace_) clock_trace_->Record(region_id, now_ms, epsilon);
        return epsilon;
    }

    mutable std::mt19937 rng_;
    mutable std::discrete_distribution<size_t> dist_;
    mutable TxnId next_txn_id_{1};
    mutable std::mt19937 home_region_rng_;
    // The separate RO stream: indices into categories per stream, and the RO generators.
    std::vector<size_t> rw_category_indices_;
    std::vector<size_t> ro_category_indices_;
    mutable std::discrete_distribution<size_t> ro_dist_;
    mutable std::mt19937 ro_rng_;
    mutable std::mt19937 ro_home_region_rng_;
    mutable TxnId next_ro_txn_id_{kRoStreamTxnIdBase};
    /// Shared with every copy of this workload, so the simulator's copy logs into it too.
    sim_core::ClockSampleTracePtr clock_trace_;

    /// @throws std::invalid_argument if there are RO categories and the environment's clock error
    ///         and uncertainty are not both sawtooths.
    void init_clock(uint32_t seed) {
        // Seeded off the workload seed, but offset: seeding it like rng_ would make the two emit
        // the same underlying variates, correlating epsilon with category and key selection. The
        // constant is arbitrary (golden ratio, as used in hashing).
        const uint32_t clock_seed = seed ^ 0x9E3779B9u;
        if (HasROCategories()) {
            clock = sim_core::MakeSawtoothClock(environment, clock_seed, db.kNumRegions,
                                                "Spanner with read-only transactions");
        } else {
            clock = std::make_shared<const sim_core::SyncedClock>(
                environment, clock_seed, sim_core::SyncedClock::UncertaintyOnly{});
        }
    }

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        if (weights.empty()) {
            weights.push_back(1.0);
        }
        dist_ = std::discrete_distribution<size_t>(weights.begin(), weights.end());

        if (environment.clock_uncertainty_ms_epsilon.empty()) {
            throw std::invalid_argument(
                "Workload '" + name + "' has no clock_uncertainty_ms_epsilon: the environment is "
                "mandatory for Spanner and must not be defaulted");
        }
    }
};

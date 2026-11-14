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
#include "simulations/core/clocks/ClockSampleTrace.h"
#include "simulations/core/clocks/Environment.h"
#include "simulations/core/workload/HomeRegion.h"

constexpr uint32_t kDefaultWorkloadSeed = sim_core::kDefaultWorkloadSeed;

class Workload {
public:
    std::string name{""};
    /// Total request rate, over both streams if RO is a separate one (sim_core::TxnStreams).
    double kTxnPerSecond{1.0};
    double min_simulation_duration_ms{1000.0};
    bool restart_aborted_txns{false};

    // CockroachDB Simulator configuration fields
    double uncertainty_refresh_latency_ms{15.0};
    double local_read_refresh_latency_ms{6.0};
    double remote_read_refresh_latency_ms{200.0};
    double wrtt_ms{200.0};
    double in_region_read_time_ms{0.0};
    double in_region_write_time_ms{0.0};
    double in_region_compute_time_ms{0.0};
    uint32_t seed{kDefaultWorkloadSeed};

    /// Whether a transaction that has read nothing still pays a read refresh on a timestamp push.
    /// Default false, i.e. the refresh is skipped: VerifyReadRefreshSuccessful iterates
    /// successfully_read_keys, so on an empty set it verifies nothing and returns true, and real
    /// CockroachDB forwards the timestamp for free when there are no refresh spans. Set true to
    /// restore the old behaviour, which charges a full WRTT for that no-op and lets local commits
    /// land during the wait -- a second push is an abort, so a remote write-only transaction can
    /// then never commit on a hot key.
    bool no_skip_read_refresh_on_empty_read_set{false};

    // Clock settings for the run, supplied per batch from the --environment file. Cockroach reads
    // environment.clock_error_ms_epsilon and environment.clock_max_offset_ms.
    sim_core::Environment environment;

    std::vector<std::pair<TxnCategory, double>> categories;
    Database db;

    Workload(std::string wl_name,
             double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             sim_core::Environment env,
             double wrtt_ms = 200.0,
             double min_duration_ms = 1000.0,
             uint32_t workload_seed = kDefaultWorkloadSeed,
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          wrtt_ms(wrtt_ms),
          seed(workload_seed),
          environment(std::move(env)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(workload_seed),
          ro_rng_(workload_seed ^ sim_core::kRoStreamSeedOffset) {
        init_distribution();
    }

    Workload(double txn_per_second,
             std::vector<std::pair<TxnCategory, double>> categories,
             Database database,
             sim_core::Environment env,
             double wrtt_ms = 200.0,
             double uncertainty_refresh_latency = 15.0,
             double local_read_refresh_latency = 6.0,
             double remote_read_refresh_latency = 200.0,
             double min_duration_ms = 1000.0,
             uint32_t workload_seed = kDefaultWorkloadSeed,
             std::string wl_name = "",
             bool restart_aborted = false)
        : name(std::move(wl_name)),
          kTxnPerSecond(txn_per_second),
          min_simulation_duration_ms(min_duration_ms),
          restart_aborted_txns(restart_aborted),
          uncertainty_refresh_latency_ms(uncertainty_refresh_latency),
          local_read_refresh_latency_ms(local_read_refresh_latency),
          remote_read_refresh_latency_ms(remote_read_refresh_latency),
          wrtt_ms(wrtt_ms),
          seed(workload_seed),
          environment(std::move(env)),
          categories(std::move(categories)),
          db(std::move(database)),
          rng_(workload_seed),
          ro_rng_(workload_seed ^ sim_core::kRoStreamSeedOffset) {
        init_distribution();
    }

    static Workload FromJson(const Json::Value& root, uint32_t seed = kDefaultWorkloadSeed, sim_core::Environment env = {}) {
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
        check_field(root, "in_region_read_time_ms", "workload root JSON");
        check_field(root, "in_region_write_time_ms", "workload root JSON");
        check_field(root, "in_region_compute_time_ms", "workload root JSON");
        check_field(root, "tables", "workload root JSON");
        check_field(root, "categories", "workload root JSON");

        double min_duration_ms = root["min_simulation_duration_ms"].asDouble();
        double wrtt_ms = root["wrtt_ms"].asDouble();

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
            check_field(cat_val, "no_contention_phase_1", "category object");
            check_field(cat_val, "read_timestamp_marked", "category object");
            check_field(cat_val, "write_intent_stored", "category object");
            check_field(cat_val, "no_contention_phase_2", "category object");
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

            // A read-only category uses only no_contention_phase_1: the simulator times the rest
            // itself, so read_timestamp_marked, write_intent_stored and no_contention_phase_2 can be 0.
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
                    std::move(env), wrtt_ms, min_duration_ms, seed, restart_aborted);
        wl.in_region_read_time_ms = root["in_region_read_time_ms"].asDouble();
        wl.in_region_write_time_ms = root["in_region_write_time_ms"].asDouble();
        wl.in_region_compute_time_ms = root["in_region_compute_time_ms"].asDouble();
        // Optional: absent means false, so workloads written before the flag existed keep the
        // default of skipping the refresh rather than failing to parse.
        if (root.isMember("no_skip_read_refresh_on_empty_read_set")) {
            wl.no_skip_read_refresh_on_empty_read_set =
                root["no_skip_read_refresh_on_empty_read_set"].asBool();
        }
        wl.InitStreams(root.isMember("ro_txn_per_second")
                           ? std::optional<double>(root["ro_txn_per_second"].asDouble())
                           : std::nullopt);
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

    /// @param region_id Region whose clock is read -- the transaction's home region, since the
    ///                  gateway there assigns the timestamp.
    /// @param now_ms Current simulation time. Must not precede this region's previous sample.
    /// @param ro_stream Whether the txn is on the separate RO stream, which draws from its own
    ///                  generator so that the RW stream's draws match an RO-free run.
    double SampleClockError(uint32_t region_id, double now_ms, bool ro_stream = false) const {
        // A usable clock is an invariant established by init_distribution().
        double error = environment.clock_error_ms_epsilon.GetValueAtTime(region_id, now_ms,
                                                                         ro_stream ? ro_rng_ : rng_);
        if (clock_trace_) clock_trace_->Record(region_id, now_ms, error);
        return error;
    }

    /// Starts logging every clock error this workload samples, for the clock-sample plot.
    /// Call before the simulator is constructed: the simulator takes the workload by value,
    /// and that copy shares the log.
    void EnableClockSampleTrace() {
        clock_trace_ = std::make_shared<sim_core::ClockSampleTrace>();
    }

    /// Null unless EnableClockSampleTrace() was called.
    const sim_core::ClockSampleTracePtr& clock_sample_trace() const { return clock_trace_; }

    /// The next txn of the RW stream: every category, unless there is a separate RO stream.
    Transaction GetNextTxn(double start_time) const {
        if (categories.empty()) {
            throw std::runtime_error("Cannot generate transaction from empty workload categories");
        }
        return MakeTxn(streams_.NextRwCategory(rng_), start_time, next_txn_id_, /*ro_stream=*/false);
    }

    /// The next txn of the separate RO stream, drawn from a generator of its own.
    Transaction GetNextRoTxn(double start_time) const {
        return MakeTxn(streams_.NextRoCategory(ro_rng_), start_time, next_ro_txn_id_, /*ro_stream=*/true);
    }

    const sim_core::TxnStreams& streams() const { return streams_; }

private:
    Transaction MakeTxn(size_t cat_idx, double start_time, TxnId& next_id, bool ro_stream) const {
        std::mt19937& rng = ro_stream ? ro_rng_ : rng_;
        auto category = categories[cat_idx].first;

        if (category.is_random_home_region && db.kNumRegions > 0) {
            std::uniform_int_distribution<uint32_t> home_dist(0, db.kNumRegions - 1);
            category.home_region_id = home_dist(rng);
        }

        auto keys = sim_core::GenerateKeys(category.table_data_access_patterns, db, rng);

        double clock_error = SampleClockError(category.home_region_id, start_time, ro_stream);
        double initial_commit_ts = start_time + clock_error;

        return Transaction(next_id++,
                           category,
                           start_time, // original_start_timestamp
                           start_time, // start_timestamp
                           category.home_region_id,
                           environment.clock_max_offset_ms,
                           cat_idx,
                           std::move(keys.read_keys),
                           std::move(keys.write_keys),
                           1, // attempt_count 1
                           initial_commit_ts);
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
    mutable std::mt19937 rng_;
    sim_core::TxnStreams streams_;
    mutable TxnId next_txn_id_{0};
    // The separate RO stream's generator.
    mutable std::mt19937 ro_rng_;
    mutable TxnId next_ro_txn_id_{sim_core::kRoStreamTxnIdBase};

    void init_distribution() {
        std::vector<double> weights;
        for (const auto& pair : categories) {
            weights.push_back(pair.second);
        }
        streams_ = sim_core::TxnStreams::Single(weights, kTxnPerSecond);

        if (environment.clock_error_ms_epsilon.empty()) {
            throw std::invalid_argument(
                "Workload '" + name + "' has no clock_error_ms_epsilon: the environment is "
                "mandatory for Cockroach and must not be defaulted");
        }
        if (environment.clock_error_ms_epsilon.kind() == sim_core::ClockFunction::Kind::kDistribution) {
            double prob_sum = 0.0;
            for (const auto& ep : environment.clock_error_ms_epsilon.distribution()) {
                prob_sum += ep.prob;
            }
            if (std::abs(prob_sum - 1.0) > 1e-6) {
                throw std::invalid_argument(
                    "Probabilities in clock_error_ms_epsilon must sum up to 1.0");
            }
        }
    }
};

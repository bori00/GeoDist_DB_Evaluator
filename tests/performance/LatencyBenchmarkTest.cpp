#include <gtest/gtest.h>
#include "LatencyBenchmark.h"
#include "BenchmarkCsvWriter.h"
#include "BenchmarkConfig.h"
#include "DSQLLatencyAndAbortEstimator.h"
#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include <fstream>
#include <cstdio>

namespace performance {

TEST(LatencyBenchmarkTest, RunBenchmarkAndWriteCsv) {
    // 1. Create a simple workload
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type(geo, access_pattern);
    
    std::vector<TxnTypeAndData> txn_types = {
        {txn_type, 1.0}
    };
    auto workload = std::make_shared<Workload>(10, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    // 2. Setup benchmark with models compatible with MRR workload
    LatencyBenchmark benchmark;
    benchmark.AddWorkload("test_workload", workload, db_size);
    benchmark.AddModel("DSQL", [](std::shared_ptr<const DBSize> db, const Workload& wl) {
        return std::make_shared<DSQLLatencyAndAbortEstimator>(db, wl);
    });
    benchmark.AddModel("SpannerNetworkingOnly", [](std::shared_ptr<const DBSize> db, const Workload& wl) {
        return std::make_shared<SpannerNetworkingOnlyLatencyAndAbortEstimator>(db, wl);
    });

    // 3. Run benchmark
    auto results = benchmark.Run();
    
    ASSERT_EQ(results.size(), 2);
    EXPECT_EQ(results[0].workload->name, "test_workload");
    EXPECT_EQ(results[0].success_latencies.size(), 1);
    EXPECT_EQ(results[0].abort_latencies.size(), 1);

    // 4. Save results to CSV
    std::string csv_path = "test_benchmark_results.csv";
    bool success = BenchmarkCsvWriter::WriteLatencyResults(csv_path, results);
    EXPECT_TRUE(success);

    // Test writing abort probability results
    std::string abort_csv_path = "test_benchmark_abort_probs.csv";
    bool abort_success = BenchmarkCsvWriter::WriteAbortProbabilityResults(abort_csv_path, results);
    EXPECT_TRUE(abort_success);

    // 5. Verify files were created and are not empty
    std::ifstream file(csv_path);
    ASSERT_TRUE(file.is_open());
    
    std::string line;
    // Check header
    std::getline(file, line);
    EXPECT_EQ(line, "workload,model,txn_index,txn_name,txn_category,latency_type,avg,p25,p50,p75,p90,p99,p100");

    // Check at least one data row
    bool has_data = false;
    while (std::getline(file, line)) {
        has_data = true;
        // Verify it starts with workload name
        EXPECT_EQ(line.rfind("test_workload,", 0), 0);
    }
    EXPECT_TRUE(has_data);
    file.close();

    // Verify abort probability file has correct header
    std::ifstream abort_file(abort_csv_path);
    ASSERT_TRUE(abort_file.is_open());
    std::getline(abort_file, line);
    EXPECT_EQ(line, "workload,model,txn_index,txn_name,txn_category,attempt,abort_probability");
    abort_file.close();

    // Clean up
    std::remove(csv_path.c_str());
    std::remove(abort_csv_path.c_str());
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfig) {
    // 1. Write mock workload JSON
    const std::string workload_filename = "test_benchmark_workload.json";
    std::ofstream wl_file(workload_filename);
    wl_file << R"({
  "name": "test_valid_workload",
  "db_size": {
    "region_count": 3,
    "keys_per_region_count": 100
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "name": "test_txn",
      "proportion": 1.0,
      "distribution": "SR",
      "locality": "Home",
      "replication": "MRR",
      "GlobalPattern": {
        "read_key_count": 1,
        "write_key_count": 1
      }
    }
  ]
})";
    wl_file.close();

    // 2. Write mock benchmark config JSON
    const std::string config_filename = "test_benchmark_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "workload_filepaths": [
    "test_benchmark_workload.json"
  ],
  "models": [
    "DSQL",
    "SpannerNetworkingOnly"
  ]
})";
    cfg_file.close();

    // 3. Read config
    try {
        BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
        
        // 4. Assertions
        const auto& workloads = config.GetWorkloads();
        ASSERT_EQ(workloads.size(), 1);
        ASSERT_NE(workloads[0], nullptr);
        EXPECT_EQ(workloads[0]->name, "test_valid_workload");
        EXPECT_EQ(workloads[0]->db_size->kRegionCount, 3);
        auto global_db = dynamic_cast<const GlobalDBSize*>(workloads[0]->db_size.get());
        ASSERT_NE(global_db, nullptr);
        EXPECT_EQ(global_db->kKeysPerRegionCount, 100);

        const auto& models = config.GetModels();
        ASSERT_EQ(models.size(), 2);
        EXPECT_EQ(models[0], "DSQL");
        EXPECT_EQ(models[1], "SpannerNetworkingOnly");

    } catch (const std::exception& e) {
        FAIL() << "Reading config threw an exception: " << e.what();
    }

    // Clean up
    std::remove(workload_filename.c_str());
    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfigUnsupportedModel) {
    const std::string config_filename = "test_unsupported_model_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "workload_filepaths": [],
  "models": [
    "DSQL",
    "InvalidModelName"
  ]
})";
    cfg_file.close();

    EXPECT_THROW({
        BenchmarkConfig::ReadConfig(config_filename);
    }, std::invalid_argument);

    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfigWithEnvironment) {
    const std::string config_filename = "test_env_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "environment": {
    "in_region_txn_read_time_ms": 10,
    "in_region_txn_write_time_ms": 12,
    "compute_time_ms": 14,
    "wrtt_ms": 150
  },
  "workload_filepaths": [],
  "models": ["DSQL"]
})";
    cfg_file.close();

    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    const auto& env = config.GetEnvironment();
    EXPECT_EQ(env.kInRegionTxnReadTimeMs, 10);
    EXPECT_EQ(env.kInRegionTxnWriteTimeMs, 12);
    EXPECT_EQ(env.kComputeTimeMs, 14);
    EXPECT_EQ(env.kWRTTMs, 150);

    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfigWithPartialEnvironment) {
    const std::string config_filename = "test_partial_env_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "environment": {
    "wrtt_ms": 300
  },
  "workload_filepaths": [],
  "models": ["DSQL"]
})";
    cfg_file.close();

    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    const auto& env = config.GetEnvironment();
    EXPECT_EQ(env.kInRegionTxnReadTimeMs, kDefaultEnvironment.kInRegionTxnReadTimeMs);
    EXPECT_EQ(env.kInRegionTxnWriteTimeMs, kDefaultEnvironment.kInRegionTxnWriteTimeMs);
    EXPECT_EQ(env.kComputeTimeMs, kDefaultEnvironment.kComputeTimeMs);
    EXPECT_EQ(env.kClockUncertaintyMsEpsilon, kDefaultEnvironment.kClockUncertaintyMsEpsilon);
    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, EnvironmentClockUncertaintyDefaultAndJson) {
    performance::Environment default_env;
    ASSERT_EQ(default_env.kClockUncertaintyMsEpsilon.size(), 3u);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[0].value, 1.0);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[0].prob, 0.2);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[1].value, 4.0);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[1].prob, 0.6);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[2].value, 7.0);
    EXPECT_DOUBLE_EQ(default_env.kClockUncertaintyMsEpsilon[2].prob, 0.2);

    Json::Value json_obj;
    Json::Value array_val(Json::arrayValue);
    Json::Value item1(Json::objectValue);
    item1["value"] = 2.0;
    item1["prob"] = 0.5;
    Json::Value item2(Json::objectValue);
    item2["value"] = 5.0;
    item2["prob"] = 0.5;
    array_val.append(item1);
    array_val.append(item2);
    json_obj["clock_uncertainty_ms_epsilon"] = array_val;

    performance::Environment parsed_env = performance::Environment::FromJson(json_obj);
    ASSERT_EQ(parsed_env.kClockUncertaintyMsEpsilon.size(), 2u);
    EXPECT_DOUBLE_EQ(parsed_env.kClockUncertaintyMsEpsilon[0].value, 2.0);
    EXPECT_DOUBLE_EQ(parsed_env.kClockUncertaintyMsEpsilon[0].prob, 0.5);
    EXPECT_DOUBLE_EQ(parsed_env.kClockUncertaintyMsEpsilon[1].value, 5.0);
    EXPECT_DOUBLE_EQ(parsed_env.kClockUncertaintyMsEpsilon[1].prob, 0.5);
}
TEST(LatencyBenchmarkTest, EnvironmentCockroachParamsDefaultAndJson) {
    performance::Environment default_env;
    ASSERT_EQ(default_env.kCockroachHlcRelativeErrorPatterns.size(), 9u);
    EXPECT_DOUBLE_EQ(default_env.kCockroachHlcRelativeErrorPatterns[0].value, 0.0);
    EXPECT_DOUBLE_EQ(default_env.kCockroachHlcRelativeErrorPatterns[0].prob, 0.35);
    EXPECT_DOUBLE_EQ(default_env.kCockroachUncertaintyWindowMs, 500.0);

    Json::Value json_obj;
    Json::Value array_val(Json::arrayValue);
    Json::Value item1(Json::objectValue);
    item1["value"] = 0.0;
    item1["prob"] = 0.8;
    Json::Value item2(Json::objectValue);
    item2["value"] = 10.0;
    item2["prob"] = 0.2;
    array_val.append(item1);
    array_val.append(item2);
    json_obj["cockroach_hlc_relative_error_patterns"] = array_val;
    json_obj["cockroach_uncertainty_window_ms"] = 250.0;

    performance::Environment parsed_env = performance::Environment::FromJson(json_obj);
    ASSERT_EQ(parsed_env.kCockroachHlcRelativeErrorPatterns.size(), 2u);
    EXPECT_DOUBLE_EQ(parsed_env.kCockroachHlcRelativeErrorPatterns[0].value, 0.0);
    EXPECT_DOUBLE_EQ(parsed_env.kCockroachHlcRelativeErrorPatterns[0].prob, 0.8);
    EXPECT_DOUBLE_EQ(parsed_env.kCockroachHlcRelativeErrorPatterns[1].value, 10.0);
    EXPECT_DOUBLE_EQ(parsed_env.kCockroachHlcRelativeErrorPatterns[1].prob, 0.2);
    EXPECT_DOUBLE_EQ(parsed_env.kCockroachUncertaintyWindowMs, 250.0);
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfigWithCockroachEnvironment) {
    const std::string config_filename = "test_cockroach_env_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "environment": {
    "cockroach_uncertainty_window_ms": 300.0,
    "cockroach_hlc_relative_error_patterns": [
      {"value": 0.0, "prob": 0.5},
      {"value": 5.0, "prob": 0.5}
    ]
  },
  "workload_filepaths": [],
  "models": ["CockroachWithCC"]
})";
    cfg_file.close();

    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    const auto& env = config.GetEnvironment();
    EXPECT_DOUBLE_EQ(env.kCockroachUncertaintyWindowMs, 300.0);
    ASSERT_EQ(env.kCockroachHlcRelativeErrorPatterns.size(), 2u);
    EXPECT_DOUBLE_EQ(env.kCockroachHlcRelativeErrorPatterns[0].value, 0.0);
    EXPECT_DOUBLE_EQ(env.kCockroachHlcRelativeErrorPatterns[0].prob, 0.5);
    EXPECT_DOUBLE_EQ(env.kCockroachHlcRelativeErrorPatterns[1].value, 5.0);
    EXPECT_DOUBLE_EQ(env.kCockroachHlcRelativeErrorPatterns[1].prob, 0.5);

    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, EnvironmentInvalidProbabilitySumsThrows) {
    // 1. Clock uncertainty probabilities do not sum to 1.0
    EXPECT_THROW(({
        std::vector<ValueAndProb<double>> invalid_clock_uncertainty = {
            {1.0, 0.5},
            {4.0, 0.2}
        };
        performance::Environment env(
            performance::environment::kInRegionTxnReadTimeMs,
            performance::environment::kInRegionTxnWriteTimeMs,
            performance::environment::kComputeTimeMs,
            performance::environment::kWRTTMs,
            invalid_clock_uncertainty
        );
    }), std::invalid_argument);

    // 2. Cockroach HLC probabilities do not sum to 1.0
    EXPECT_THROW(({
        std::vector<ValueAndProb<double>> invalid_cockroach_hlc = {
            {0.0, 0.4},
            {5.0, 0.4}
        };
        performance::Environment env(
            performance::environment::kInRegionTxnReadTimeMs,
            performance::environment::kInRegionTxnWriteTimeMs,
            performance::environment::kComputeTimeMs,
            performance::environment::kWRTTMs,
            performance::environment::kClockUncertaintyMsEpsilon,
            invalid_cockroach_hlc
        );
    }), std::invalid_argument);

    // 3. JSON parsing with invalid probability sums throws
    Json::Value invalid_json;
    Json::Value array_val(Json::arrayValue);
    Json::Value item1(Json::objectValue);
    item1["value"] = 0.0;
    item1["prob"] = 0.3;
    array_val.append(item1);
    invalid_json["cockroach_hlc_relative_error_patterns"] = array_val;

    EXPECT_THROW({
        performance::Environment::FromJson(invalid_json);
    }, std::invalid_argument);
}

TEST(LatencyBenchmarkTest, ReadBenchmarkConfigWithOutputFilepaths) {
    const std::string config_filename = "test_output_paths_config.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "latency_output_filepath": "custom_latency.csv",
  "conflict_output_filepath": "custom_conflict.csv",
  "abort_output_filepath": "custom_abort.csv",
  "workload_filepaths": [],
  "models": ["DSQL"]
})";
    cfg_file.close();

    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    EXPECT_EQ(config.GetLatencyOutputFilepath(), "custom_latency.csv");
    EXPECT_EQ(config.GetConflictOutputFilepath(), "custom_conflict.csv");
    EXPECT_EQ(config.GetAbortOutputFilepath(), "custom_abort.csv");

    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, ConstructorWithBenchmarkConfig) {
    // 1. Write mock workload JSON
    const std::string workload_filename = "test_benchmark_wl_constructor.json";
    std::ofstream wl_file(workload_filename);
    wl_file << R"({
  "name": "wl_constructor_test",
  "db_size": {
    "region_count": 3,
    "keys_per_region_count": 100
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "name": "test_txn",
      "proportion": 1.0,
      "distribution": "SR",
      "locality": "Home",
      "replication": "MRR",
      "GlobalPattern": {
        "read_key_count": 1,
        "write_key_count": 1
      }
    }
  ]
})";
    wl_file.close();

    // 2. Write mock config JSON
    const std::string config_filename = "test_benchmark_cfg_constructor.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "workload_filepaths": [
    "test_benchmark_wl_constructor.json"
  ],
  "models": [
    "DSQL",
    "SpannerNetworkingOnly",
    "CockroachNetworkingOnly",
    "CockroachWithCC",
    "SingleRegionAuroraDBWithInternalRetry"
  ]
})";
    cfg_file.close();

    // 3. Read config and construct benchmark
    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    LatencyBenchmark benchmark(config);

    // 4. Run and assert
    auto results = benchmark.Run();
    ASSERT_EQ(results.size(), 5);
    EXPECT_EQ(results[0].workload->name, "wl_constructor_test");
    EXPECT_EQ(results[0].model_name, "DSQL");
    EXPECT_EQ(results[1].model_name, "SpannerNetworkingOnly");
    EXPECT_EQ(results[2].model_name, "CockroachNetworkingOnly");
    EXPECT_EQ(results[3].model_name, "CockroachWithCC");
    EXPECT_EQ(results[4].model_name, "SingleRegionAuroraDBWithInternalRetry");

    // Clean up
    std::remove(workload_filename.c_str());
    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, ConstructorWithCockroachInjectedEnvironment) {
    // 1. Write mock workload JSON
    const std::string workload_filename = "test_benchmark_wl_cockroach_env.json";
    std::ofstream wl_file(workload_filename);
    wl_file << R"({
  "name": "wl_cockroach_env_test",
  "db_size": {
    "region_count": 3,
    "keys_per_region_count": 100
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "name": "test_txn",
      "proportion": 1.0,
      "distribution": "SR",
      "locality": "Home",
      "replication": "MRR",
      "GlobalPattern": {
        "read_key_count": 1,
        "write_key_count": 1
      }
    }
  ]
})";
    wl_file.close();

    // 2. Write mock config JSON with custom Cockroach environment
    const std::string config_filename = "test_benchmark_cfg_cockroach_env.json";
    std::ofstream cfg_file(config_filename);
    cfg_file << R"({
  "environment": {
    "cockroach_uncertainty_window_ms": 100.0,
    "cockroach_hlc_relative_error_patterns": [
      {"value": 0.0, "prob": 1.0}
    ]
  },
  "workload_filepaths": [
    "test_benchmark_wl_cockroach_env.json"
  ],
  "models": [
    "CockroachWithCC"
  ]
})";
    cfg_file.close();

    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    EXPECT_DOUBLE_EQ(config.GetEnvironment().kCockroachUncertaintyWindowMs, 100.0);
    ASSERT_EQ(config.GetEnvironment().kCockroachHlcRelativeErrorPatterns.size(), 1u);
    EXPECT_DOUBLE_EQ(config.GetEnvironment().kCockroachHlcRelativeErrorPatterns[0].value, 0.0);
    EXPECT_DOUBLE_EQ(config.GetEnvironment().kCockroachHlcRelativeErrorPatterns[0].prob, 1.0);

    LatencyBenchmark benchmark(config);
    auto results = benchmark.Run();
    ASSERT_EQ(results.size(), 1);
    EXPECT_EQ(results[0].model_name, "CockroachWithCC");

    std::remove(workload_filename.c_str());
    std::remove(config_filename.c_str());
}

TEST(LatencyBenchmarkTest, RunConflictEvaluationAndWriteCsv) {
    // 1. Create a workload with 2 txn types
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_a = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_a);

    auto access_pattern_b = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_b(geo_b, access_pattern_b);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 0.5},
        {txn_b, 0.5}
    };
    auto workload = std::make_shared<Workload>(10, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 100);

    LatencyBenchmark benchmark;
    benchmark.AddWorkload("test_conflict_workload", workload, db_size);

    // 2. Evaluate conflict probabilities
    auto results = benchmark.RunConflictEvaluation();
    
    // 2 txn types -> 2x2 = 4 combinations
    ASSERT_EQ(results.size(), 4);
    
    EXPECT_EQ(results[0].blocker_txn_index, 0);
    EXPECT_EQ(results[0].blocked_txn_index, 0);
    
    EXPECT_EQ(results[1].blocker_txn_index, 0);
    EXPECT_EQ(results[1].blocked_txn_index, 1);

    EXPECT_EQ(results[2].blocker_txn_index, 1);
    EXPECT_EQ(results[2].blocked_txn_index, 0);

    EXPECT_EQ(results[3].blocker_txn_index, 1);
    EXPECT_EQ(results[3].blocked_txn_index, 1);

    // 3. Write results to CSV
    std::string csv_path = "test_conflict_results.csv";
    bool success = BenchmarkCsvWriter::WriteConflictResults(csv_path, results);
    EXPECT_TRUE(success);

    // 4. Verify CSV structure
    std::ifstream file(csv_path);
    ASSERT_TRUE(file.is_open());
    
    std::string line;
    std::getline(file, line);
    EXPECT_EQ(line, "workload,blocker_index,blocker_name,blocker_category,blocked_index,blocked_name,blocked_category,prob_rw,prob_wr,prob_ww");
    
    int row_count = 0;
    while (std::getline(file, line)) {
        row_count++;
        EXPECT_EQ(line.rfind("test_conflict_workload,", 0), 0);
    }
    EXPECT_EQ(row_count, 4);
    file.close();

    std::remove(csv_path.c_str());
}

} // namespace performance

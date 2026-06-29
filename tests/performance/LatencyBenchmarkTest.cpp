#include <gtest/gtest.h>
#include "LatencyBenchmark.h"
#include "BenchmarkCsvWriter.h"
#include "BenchmarkConfig.h"
#include <fstream>
#include <cstdio>

namespace performance {

TEST(LatencyBenchmarkTest, RunBenchmarkAndWriteCsv) {
    // 1. Create a simple workload
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_type(geo, access_pattern);
    
    std::vector<TxnTypeAndData> txn_types = {
        {txn_type, 1.0}
    };
    auto workload = std::make_shared<Workload>(10, txn_types);
    auto db_size = std::make_shared<DBSize>(3, 100);

    // 2. Setup benchmark
    LatencyBenchmark benchmark;
    benchmark.AddWorkload("test_workload", workload, db_size);
    benchmark.AddDefaultModels();

    // 3. Run benchmark
    auto results = benchmark.Run();
    
    // We added 3 default models, so we should get 3 results
    ASSERT_EQ(results.size(), 3);
    EXPECT_EQ(results[0].workload->name, "test_workload");
    EXPECT_EQ(results[0].success_latencies.size(), 1);
    EXPECT_EQ(results[0].abort_latencies.size(), 1);

    // 4. Save results to CSV
    std::string csv_path = "test_benchmark_results.csv";
    bool success = BenchmarkCsvWriter::WriteResults(csv_path, results);
    EXPECT_TRUE(success);

    // 5. Verify file was created and is not empty
    std::ifstream file(csv_path);
    ASSERT_TRUE(file.is_open());
    
    std::string line;
    // Check header
    std::getline(file, line);
    EXPECT_EQ(line, "workload,model,txn_index,txn_category,latency_type,avg,p25,p50,p75,p90,p99,p100");

    // Check at least one data row
    bool has_data = false;
    while (std::getline(file, line)) {
        has_data = true;
        // Verify it starts with workload name
        EXPECT_EQ(line.rfind("test_workload,", 0), 0);
    }
    EXPECT_TRUE(has_data);
    file.close();

    // Clean up
    std::remove(csv_path.c_str());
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
  "txn_types": []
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
        EXPECT_EQ(workloads[0]->db_size->kKeysPerRegionCount, 100);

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
  "txn_types": []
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
    "SpannerNetworkingOnly"
  ]
})";
    cfg_file.close();

    // 3. Read config and construct benchmark
    BenchmarkConfig config = BenchmarkConfig::ReadConfig(config_filename);
    LatencyBenchmark benchmark(config);

    // 4. Run and assert
    auto results = benchmark.Run();
    ASSERT_EQ(results.size(), 2);
    EXPECT_EQ(results[0].workload->name, "wl_constructor_test");
    EXPECT_EQ(results[0].model_name, "DSQL");
    EXPECT_EQ(results[1].model_name, "SpannerNetworkingOnly");

    // Clean up
    std::remove(workload_filename.c_str());
    std::remove(config_filename.c_str());
}

} // namespace performance

//
// Created by bori on 6/29/26.
//

#include <gtest/gtest.h>
#include "LatencyBenchmark.h"
#include "BenchmarkCsvWriter.h"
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

} // namespace performance

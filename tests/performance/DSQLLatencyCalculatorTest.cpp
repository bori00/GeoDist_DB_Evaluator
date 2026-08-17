#include <gtest/gtest.h>
#include "../../dsql_simulator/DSQLLatencyCalculator.h"
#include "../../dsql_simulator/DSQLWorkload.h"
#include "../../dsql_simulator/DSQLSimulator.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>
#include <limits>

namespace fs = std::filesystem;

class DSQLLatencyCalculatorTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Create a test database
        std::map<std::string, DSQLTable> tables;
        tables.emplace("Hot", DSQLTable(100));
        tables.emplace("Cold", DSQLTable(1000));
        test_db_ = DSQLDatabase(3, std::move(tables));

        // Category 0: SR (succ = 12 + 106 = 118 ms, abort = 12 + 0 = 12 ms)
        DSQLTxnCategory cat0(12.0, 106.0, 0.0, 0.0, {});
        // Category 1: MR (succ = 112 + 106 = 218 ms, abort = 112 + 0 = 112 ms)
        DSQLTxnCategory cat1(112.0, 106.0, 0.0, 0.0, {});

        categories_ = {
            {cat0, 0.7},
            {cat1, 0.3}
        };

        workload_ = std::make_unique<DSQLWorkload>(
            "test_workload",
            100.0,
            categories_,
            test_db_,
            100.0,
            1000.0,
            42,
            true
        );
    }

    DSQLDatabase test_db_{0, {}};
    std::vector<std::pair<DSQLTxnCategory, double>> categories_;
    std::unique_ptr<DSQLWorkload> workload_;
};

TEST_F(DSQLLatencyCalculatorTest, ZeroAbortRateTest) {
    double succ_lat = 118.0;
    double ab_lat = 12.0;
    double abort_rate = 0.0;

    auto result = DSQLLatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);
    EXPECT_DOUBLE_EQ(result.avg_latency, 118.0);
    EXPECT_DOUBLE_EQ(result.p25, 118.0);
    EXPECT_DOUBLE_EQ(result.p50, 118.0);
    EXPECT_DOUBLE_EQ(result.p75, 118.0);
    EXPECT_DOUBLE_EQ(result.p90, 118.0);
    EXPECT_DOUBLE_EQ(result.p99, 118.0);
    EXPECT_DOUBLE_EQ(result.p100, 118.0);
    ASSERT_EQ(result.distribution.size(), 1);
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 118.0);
    EXPECT_DOUBLE_EQ(result.distribution[0].second, 1.0);
}

TEST_F(DSQLLatencyCalculatorTest, NonZeroAbortRateDistributionTest) {
    double succ_lat = 100.0;
    double ab_lat = 50.0;
    double abort_rate = 0.3;

    auto result = DSQLLatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);

    // Distribution matches 6 attempts until probability < 0.001:
    // Attempt 1 (100.0): prob ~ 0.700511
    // Attempt 2 (150.0): prob ~ 0.210153
    // Attempt 3 (200.0): prob ~ 0.063046
    // Attempt 4 (250.0): prob ~ 0.018914
    // Attempt 5 (300.0): prob ~ 0.005674
    // Attempt 6 (350.0): prob ~ 0.001702
    ASSERT_EQ(result.distribution.size(), 6);
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 100.0);
    EXPECT_NEAR(result.distribution[0].second, 0.70051067, 1e-5);
    EXPECT_DOUBLE_EQ(result.distribution[1].first, 150.0);
    EXPECT_NEAR(result.distribution[1].second, 0.21015320, 1e-5);
    EXPECT_DOUBLE_EQ(result.distribution[2].first, 200.0);
    EXPECT_NEAR(result.distribution[2].second, 0.06304596, 1e-5);

    // Percentiles
    // P25: cumulative prob at 100.0 is 0.7005 > 0.25 -> 100.0
    EXPECT_DOUBLE_EQ(result.p25, 100.0);
    // P50: cumulative prob at 100.0 is 0.7005 > 0.50 -> 100.0
    EXPECT_DOUBLE_EQ(result.p50, 100.0);
    // P75: cumulative prob at 100.0 is 0.7005 < 0.75, at 150.0 is 0.9106 > 0.75 -> 150.0
    EXPECT_DOUBLE_EQ(result.p75, 150.0);
    // P90: cumulative prob at 150.0 is 0.9106 > 0.90 -> 150.0
    EXPECT_DOUBLE_EQ(result.p90, 150.0);
    // P99: cumulative prob at 250.0 is 0.9926 > 0.99 -> 250.0
    EXPECT_DOUBLE_EQ(result.p99, 250.0);
    // P100: last element -> 350.0
    EXPECT_DOUBLE_EQ(result.p100, 350.0);

    // Expected average: sum(val * prob) ~ 121.43
    EXPECT_NEAR(result.avg_latency, 121.43, 0.5);
}

TEST_F(DSQLLatencyCalculatorTest, SaturatedAbortRateTest) {
    double succ_lat = 118.0;
    double ab_lat = 12.0;

    // Test with is_saturated = true
    auto result_sat = DSQLLatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, 0.5, true);
    EXPECT_TRUE(result_sat.is_saturated);
    EXPECT_TRUE(std::isinf(result_sat.avg_latency));
    EXPECT_TRUE(std::isinf(result_sat.p25));
    EXPECT_TRUE(std::isinf(result_sat.p50));
    EXPECT_TRUE(std::isinf(result_sat.p75));
    EXPECT_TRUE(std::isinf(result_sat.p90));
    EXPECT_TRUE(std::isinf(result_sat.p99));
    EXPECT_TRUE(std::isinf(result_sat.p100));

    // Test with abort_rate = 1.0
    auto result_rate1 = DSQLLatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, 1.0, false);
    EXPECT_TRUE(result_rate1.is_saturated);
    EXPECT_TRUE(std::isinf(result_rate1.avg_latency));
}

TEST_F(DSQLLatencyCalculatorTest, WorkloadLatenciesCalculationTest) {
    std::vector<double> abort_rates = {0.1, 0.4};

    auto results = DSQLLatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    ASSERT_EQ(results.size(), 2);

    // Category 0: SR (succ = 118, abort = 12, rate = 0.1)
    EXPECT_EQ(results[0].category_index, 0);
    EXPECT_FALSE(results[0].is_saturated);
    EXPECT_DOUBLE_EQ(results[0].p25, 118.0);
    EXPECT_DOUBLE_EQ(results[0].p50, 118.0);
    EXPECT_NEAR(results[0].avg_latency, 119.33, 0.5);

    // Category 1: MR (succ = 218, abort = 112, rate = 0.4)
    EXPECT_EQ(results[1].category_index, 1);
    EXPECT_FALSE(results[1].is_saturated);
    EXPECT_DOUBLE_EQ(results[1].p25, 218.0);
    EXPECT_DOUBLE_EQ(results[1].p50, 218.0);
    EXPECT_NEAR(results[1].avg_latency, 292.67, 1.0);
}

TEST_F(DSQLLatencyCalculatorTest, ExportLatenciesCsvTest) {
    fs::path temp_csv = fs::temp_directory_path() / "test_dsql_latency_results.csv";
    if (fs::exists(temp_csv)) {
        fs::remove(temp_csv);
    }

    std::vector<double> abort_rates = {0.0, 0.3};
    auto results = DSQLLatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    bool export_ok = DSQLLatencyCalculator::ExportLatenciesCsv(temp_csv.string(), workload_->name, results);
    EXPECT_TRUE(export_ok);
    EXPECT_TRUE(fs::exists(temp_csv));

    std::ifstream file(temp_csv.string());
    ASSERT_TRUE(file.is_open());

    std::string header;
    std::getline(file, header);
    EXPECT_EQ(header, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");

    std::string row0, row1;
    std::getline(file, row0);
    std::getline(file, row1);

    EXPECT_TRUE(row0.find("test_workload,0,118,118,118,118,118,118,118") != std::string::npos);
    EXPECT_TRUE(row1.find("test_workload,1,") != std::string::npos);

    file.close();
    fs::remove(temp_csv);
}

TEST_F(DSQLLatencyCalculatorTest, SimulatorIntegrationTest) {
    DSQLSimulator simulator(*workload_);
    simulator.Run();

    auto latencies = simulator.ComputeOverallLatencies();
    ASSERT_EQ(latencies.size(), 2);

    fs::path temp_csv = fs::temp_directory_path() / "test_dsql_sim_latencies.csv";
    if (fs::exists(temp_csv)) {
        fs::remove(temp_csv);
    }

    bool export_ok = simulator.ExportLatenciesCsv(temp_csv.string());
    EXPECT_TRUE(export_ok);
    EXPECT_TRUE(fs::exists(temp_csv));

    std::ifstream file(temp_csv.string());
    ASSERT_TRUE(file.is_open());
    std::string header;
    std::getline(file, header);
    EXPECT_EQ(header, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");

    file.close();
    fs::remove(temp_csv);
}

TEST_F(DSQLLatencyCalculatorTest, RejectLatencyRequiredInJsonTest) {
    std::string json_with_reject = R"({
        "name": "test_reject_wl",
        "min_simulation_duration_ms": 1000.0,
        "txn_per_second": 100.0,
        "num_regions": 3,
        "restart_aborted_txns": true,
        "kWRTTMs": 100.0,
        "tables": [
            { "name": "Hot", "num_keys_per_region": 100 }
        ],
        "categories": [
            {
                "weight": 1.0,
                "pre_commit_decide_latency_ms": 12.0,
                "post_commit_latency_ms": 106.0,
                "post_abort_latency_ms": 0.0,
                "reject_latency_ms": 0.0,
                "access_patterns": [
                    {
                        "type": "global",
                        "table_name": "Hot",
                        "num_keys_to_read": 1,
                        "num_keys_to_write": 1
                    }
                ]
            }
        ]
    })";

    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errs;
    std::stringstream ss(json_with_reject);
    ASSERT_TRUE(Json::parseFromStream(builder, ss, &root, &errs));

    // Should succeed when reject_latency_ms is present
    EXPECT_NO_THROW({
        DSQLWorkload wl = DSQLWorkload::FromJson(root);
        EXPECT_DOUBLE_EQ(wl.categories[0].first.total_abort_latency, 12.0);
    });

    // Should throw when reject_latency_ms is missing
    root["categories"][0].removeMember("reject_latency_ms");
    EXPECT_THROW({
        DSQLWorkload wl = DSQLWorkload::FromJson(root);
    }, std::runtime_error);
}

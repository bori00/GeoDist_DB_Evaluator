#include <gtest/gtest.h>
#include "../../singleregion_ssi_simulator/SSILatencyCalculator.h"
#include "../../singleregion_ssi_simulator/Workload.h"
#include "../../singleregion_ssi_simulator/SSISimulator.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>
#include <limits>

namespace fs = std::filesystem;

class SSILatencyCalculatorTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Create test database with 3 regions and 0 in-DB retries
        std::map<std::string, Table> tables;
        tables.emplace("Hot", Table(10000));
        tables.emplace("Cold", Table(10000));
        test_db_ = Database(3, 0, std::move(tables));

        // Category 0: regional
        std::map<uint32_t, RegionAccessPattern> reg_pats0;
        reg_pats0[0] = RegionAccessPattern{1, 1};
        std::vector<std::shared_ptr<TxnTableDataAccessPattern>> pats0;
        pats0.push_back(std::make_shared<RegionalTxnTableDataAccessPattern>("Hot", reg_pats0));
        TxnCategory cat0(pats0);

        // Category 1: global
        std::vector<std::shared_ptr<TxnTableDataAccessPattern>> pats1;
        pats1.push_back(std::make_shared<GlobalTxnTableDataAccessPattern>("Hot", 1, 1));
        TxnCategory cat1(pats1);

        categories_ = {
            {cat0, 0.7},
            {cat1, 0.3}
        };

        workload_ = std::make_unique<Workload>(
            "test_ssi_workload",
            20.0,
            categories_,
            test_db_,
            100.0, // WRTT
            6.0,   // read
            6.0,   // write
            6.0,   // compute
            1000.0,
            42,
            true
        );
    }

    Database test_db_{0, 0, {}};
    std::vector<std::pair<TxnCategory, double>> categories_;
    std::unique_ptr<Workload> workload_;
};

TEST_F(SSILatencyCalculatorTest, ZeroAbortRateTest) {
    double in_db_succ = 18.0;
    double in_db_abort = 12.0;
    double wrtt_ms = 100.0;
    uint32_t num_regions = 3;
    uint32_t max_attempts_in_db = 1;
    double abort_rate = 0.0;

    auto result = SSILatencyCalculator::CalculateCategoryLatency(
        0, in_db_succ, in_db_abort, wrtt_ms, num_regions, max_attempts_in_db, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);

    // Local: 18.0 ms (prob 1/3), Remote: 118.0 ms (prob 2/3)
    // Avg = 1/3 * 18 + 2/3 * 118 = 6 + 78.6666667 = 84.6666667
    EXPECT_NEAR(result.avg_latency, 84.6666667, 1e-4);
    EXPECT_DOUBLE_EQ(result.p25, 18.0);
    EXPECT_DOUBLE_EQ(result.p50, 118.0);
    EXPECT_DOUBLE_EQ(result.p75, 118.0);
    EXPECT_DOUBLE_EQ(result.p90, 118.0);
    EXPECT_DOUBLE_EQ(result.p99, 118.0);
    EXPECT_DOUBLE_EQ(result.p100, 118.0);
    ASSERT_EQ(result.distribution.size(), 2);
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 18.0);
    EXPECT_NEAR(result.distribution[0].second, 1.0 / 3.0, 1e-6);
    EXPECT_DOUBLE_EQ(result.distribution[1].first, 118.0);
    EXPECT_NEAR(result.distribution[1].second, 2.0 / 3.0, 1e-6);
}

TEST_F(SSILatencyCalculatorTest, NonZeroAbortRateInDbRetriesTest) {
    // Parameters:
    // - In-DB single-attempt success: read (6) + compute (6) + write (6) = 18.0 ms
    // - In-DB single-attempt abort: read (6) + compute (6) = 12.0 ms
    // - WRTT: 100.0 ms
    // - Regions: 3 (p_local = 1/3, p_remote = 2/3)
    // - max_attempts_in_db: 2 attempts in DB before rejecting to client (M = 2)
    // - Cumulative in-DB abort latency: M * in_db_abort = 2 * 12 = 24.0 ms
    // - Single attempt abort rate: p = 0.1
    // - External client abort rate (all 2 in-DB attempts fail): p_ext_abort = p^2 = 0.01
    //
    // Latency & Probability Breakdown:
    // 1. Client Attempt 1 (prob_reach_k = 1.0):
    //    - m = 0 (0 in-DB failures, succeed on attempt 1): prob = 1.0 * (1-p) = 0.9
    //      * Local (18.0 ms):  prob = 0.9 * (1/3) = 0.3
    //      * Remote (118.0 ms): prob = 0.9 * (2/3) = 0.6
    //    - m = 1 (1 in-DB failure, succeed on attempt 2): prob = 1.0 * p * (1-p) = 0.09
    //      * Local (30.0 ms):  prob = 0.09 * (1/3) = 0.03
    //      * Remote (130.0 ms): prob = 0.09 * (2/3) = 0.06
    //
    // 2. Client Attempt 2 (prob_reach_k = 0.01):
    //    - m = 0 (0 failures on attempt 2): prob = 0.01 * 0.9 = 0.009
    //      * Local (24 + 18 = 42.0 ms):         prob = 0.009 * (1/3) = 0.003
    //      * Remote (100*2 + 24 + 18 = 242.0 ms): prob = 0.009 * (2/3) = 0.006
    //    - m = 1 (1 failure on attempt 2): prob = 0.01 * 0.09 = 0.0009
    //      * Local (24 + 30 = 54.0 ms):         prob = 0.0009 * (1/3) = 0.0003
    //      * Remote (100*2 + 24 + 30 = 254.0 ms): prob = 0.0009 * (2/3) = 0.0006
    //
    // Total collected prob = 0.9999 (normalized by dividing by 0.9999).
    double in_db_succ = 18.0;
    double in_db_abort = 12.0;
    double wrtt_ms = 100.0;
    uint32_t num_regions = 3;
    uint32_t max_attempts_in_db = 2;
    double abort_rate = 0.1;

    auto result = SSILatencyCalculator::CalculateCategoryLatency(
        0, in_db_succ, in_db_abort, wrtt_ms, num_regions, max_attempts_in_db, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);

    // Distribution verification (8 discrete latency points)
    ASSERT_EQ(result.distribution.size(), 8);
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 18.0);
    EXPECT_NEAR(result.distribution[0].second, 0.3 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[1].first, 30.0);
    EXPECT_NEAR(result.distribution[1].second, 0.03 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[2].first, 42.0);
    EXPECT_NEAR(result.distribution[2].second, 0.003 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[3].first, 54.0);
    EXPECT_NEAR(result.distribution[3].second, 0.0003 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[4].first, 118.0);
    EXPECT_NEAR(result.distribution[4].second, 0.6 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[5].first, 130.0);
    EXPECT_NEAR(result.distribution[5].second, 0.06 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[6].first, 242.0);
    EXPECT_NEAR(result.distribution[6].second, 0.006 / 0.9999, 1e-6);

    EXPECT_DOUBLE_EQ(result.distribution[7].first, 254.0);
    EXPECT_NEAR(result.distribution[7].second, 0.0006 / 0.9999, 1e-6);

    // Percentiles and Average Latency
    EXPECT_NEAR(result.avg_latency, 86.6552655, 1e-4);
    EXPECT_DOUBLE_EQ(result.p25, 18.0);
    EXPECT_DOUBLE_EQ(result.p50, 118.0);
    EXPECT_DOUBLE_EQ(result.p75, 118.0);
    EXPECT_DOUBLE_EQ(result.p90, 118.0);
    EXPECT_DOUBLE_EQ(result.p99, 130.0);
    EXPECT_DOUBLE_EQ(result.p100, 254.0);
}

TEST_F(SSILatencyCalculatorTest, SaturatedAbortRateTest) {
    double in_db_succ = 18.0;
    double in_db_abort = 12.0;
    double wrtt_ms = 100.0;
    uint32_t num_regions = 3;
    uint32_t max_attempts_in_db = 1;
    double abort_rate = 1.0;

    auto result = SSILatencyCalculator::CalculateCategoryLatency(
        0, in_db_succ, in_db_abort, wrtt_ms, num_regions, max_attempts_in_db, abort_rate, false);

    EXPECT_TRUE(result.is_saturated);
    EXPECT_TRUE(std::isinf(result.avg_latency));
    EXPECT_TRUE(std::isinf(result.p25));
    EXPECT_TRUE(std::isinf(result.p50));
    EXPECT_TRUE(std::isinf(result.p75));
    EXPECT_TRUE(std::isinf(result.p90));
    EXPECT_TRUE(std::isinf(result.p99));
    EXPECT_TRUE(std::isinf(result.p100));
}

TEST_F(SSILatencyCalculatorTest, WorkloadLatenciesCalculationTest) {
    std::vector<double> abort_rates = {0.0, 0.2};
    auto results = SSILatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    ASSERT_EQ(results.size(), 2);
    EXPECT_EQ(results[0].category_index, 0);
    EXPECT_EQ(results[1].category_index, 1);
    EXPECT_NEAR(results[0].avg_latency, 84.6666667, 1e-4);
    EXPECT_GT(results[1].avg_latency, 84.66);
}

TEST_F(SSILatencyCalculatorTest, ExportLatenciesCsvTest) {
    std::vector<double> abort_rates = {0.0, 0.1};
    auto results = SSILatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    fs::path temp_csv = fs::temp_directory_path() / "test_ssi_export_latencies.csv";
    if (fs::exists(temp_csv)) {
        fs::remove(temp_csv);
    }

    bool ok = SSILatencyCalculator::ExportLatenciesCsv(temp_csv.string(), "test_ssi_wl", results);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(fs::exists(temp_csv));

    // Test appending a second workload to verify rows are preserved across runs
    bool ok2 = SSILatencyCalculator::ExportLatenciesCsv(temp_csv.string(), "test_ssi_wl_2", results);
    EXPECT_TRUE(ok2);

    std::ifstream file(temp_csv.string());
    ASSERT_TRUE(file.is_open());

    std::string header;
    std::getline(file, header);
    EXPECT_EQ(header, "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100");

    std::string line1, line2, line3, line4, extra;
    std::getline(file, line1);
    std::getline(file, line2);
    std::getline(file, line3);
    std::getline(file, line4);
    std::getline(file, extra);

    EXPECT_FALSE(line1.empty());
    EXPECT_FALSE(line2.empty());
    EXPECT_FALSE(line3.empty());
    EXPECT_FALSE(line4.empty());
    EXPECT_TRUE(extra.empty());

    file.close();
    fs::remove(temp_csv);
}

TEST_F(SSILatencyCalculatorTest, SimulatorIntegrationTest) {
    SSISimulator simulator(*workload_);
    simulator.Run();

    auto latencies = simulator.ComputeOverallLatencies();
    ASSERT_EQ(latencies.size(), 2);

    fs::path temp_csv = fs::temp_directory_path() / "test_ssi_sim_latencies.csv";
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

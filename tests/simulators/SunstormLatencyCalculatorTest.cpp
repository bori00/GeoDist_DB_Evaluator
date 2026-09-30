#include <gtest/gtest.h>
#include "simulations/sunstorm/LatencyCalculator.h"
#include "simulations/sunstorm/Workload.h"
#include "simulations/sunstorm/Simulator.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>
#include <limits>

namespace fs = std::filesystem;

class SunstormLatencyCalculatorTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Create test database with 3 regions
        std::map<std::string, Table> tables;
        tables.emplace("Hot", Table(10000));
        tables.emplace("Cold", Table(10000));
        test_db_ = Database(3, std::move(tables));

        // Category 0: SR (read=6, compute=6, write=6 -> succ = abort = 18 ms)
        std::map<uint32_t, RegionAccessPattern> reg_pats0;
        reg_pats0[0] = RegionAccessPattern{1, 1};
        std::vector<std::shared_ptr<TxnTableDataAccessPattern>> pats0;
        pats0.push_back(std::make_shared<RegionalTxnTableDataAccessPattern>("Hot", reg_pats0));
        TxnCategory cat0(0, pats0, false);

        // Category 1: MR (read=6, compute=6, write=6, wrtt=100 -> succ = abort = 118 ms)
        std::vector<std::shared_ptr<TxnTableDataAccessPattern>> pats1;
        pats1.push_back(std::make_shared<GlobalTxnTableDataAccessPattern>("Hot", 1, 1));
        TxnCategory cat1(0, pats1, false);

        categories_ = {
            {cat0, 0.7},
            {cat1, 0.3}
        };

        workload_ = std::make_unique<Workload>(
            "test_sunstorm_workload",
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

    Database test_db_{0, {}};
    std::vector<std::pair<TxnCategory, double>> categories_;
    std::unique_ptr<Workload> workload_;
};

TEST_F(SunstormLatencyCalculatorTest, ZeroAbortRateTest) {
    double succ_lat = 18.0;
    double ab_lat = 18.0;
    double abort_rate = 0.0;

    auto result = LatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);
    EXPECT_DOUBLE_EQ(result.avg_latency, 18.0);
    EXPECT_DOUBLE_EQ(result.p25, 18.0);
    EXPECT_DOUBLE_EQ(result.p50, 18.0);
    EXPECT_DOUBLE_EQ(result.p75, 18.0);
    EXPECT_DOUBLE_EQ(result.p90, 18.0);
    EXPECT_DOUBLE_EQ(result.p99, 18.0);
    EXPECT_DOUBLE_EQ(result.p100, 18.0);
    ASSERT_EQ(result.distribution.size(), 1);
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 18.0);
    EXPECT_DOUBLE_EQ(result.distribution[0].second, 1.0);
}

TEST_F(SunstormLatencyCalculatorTest, NonZeroAbortRateDistributionTest) {
    double succ_lat = 118.0;
    double ab_lat = 118.0;
    double abort_rate = 0.2;

    auto result = LatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, abort_rate, false);

    EXPECT_EQ(result.category_index, 0);
    EXPECT_FALSE(result.is_saturated);

    // Distribution:
    // Attempt 1: 118.0 ms, prob ~ 0.8
    // Attempt 2: 236.0 ms, prob ~ 0.16
    // Attempt 3: 354.0 ms, prob ~ 0.032
    // Attempt 4: 472.0 ms, prob ~ 0.0064
    // Attempt 5: 590.0 ms, prob ~ 0.00128
    EXPECT_DOUBLE_EQ(result.distribution[0].first, 118.0);
    EXPECT_DOUBLE_EQ(result.distribution[1].first, 236.0);
    EXPECT_DOUBLE_EQ(result.distribution[2].first, 354.0);

    // Percentiles
    EXPECT_DOUBLE_EQ(result.p25, 118.0);
    EXPECT_DOUBLE_EQ(result.p50, 118.0);
    EXPECT_DOUBLE_EQ(result.p75, 118.0);
    EXPECT_DOUBLE_EQ(result.p90, 236.0);
    EXPECT_DOUBLE_EQ(result.p99, 354.0);

    // Expected average: 118 / (1 - 0.2) = 147.5 ms
    EXPECT_NEAR(result.avg_latency, 147.5, 0.5);
}

TEST_F(SunstormLatencyCalculatorTest, SaturatedAbortRateTest) {
    double succ_lat = 18.0;
    double ab_lat = 18.0;

    auto result_sat = LatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, 0.5, true);
    EXPECT_TRUE(result_sat.is_saturated);
    EXPECT_TRUE(std::isinf(result_sat.avg_latency));
    EXPECT_TRUE(std::isinf(result_sat.p25));
    EXPECT_TRUE(std::isinf(result_sat.p50));
    EXPECT_TRUE(std::isinf(result_sat.p75));
    EXPECT_TRUE(std::isinf(result_sat.p90));
    EXPECT_TRUE(std::isinf(result_sat.p99));
    EXPECT_TRUE(std::isinf(result_sat.p100));

    auto result_rate1 = LatencyCalculator::CalculateCategoryLatency(0, succ_lat, ab_lat, 1.0, false);
    EXPECT_TRUE(result_rate1.is_saturated);
    EXPECT_TRUE(std::isinf(result_rate1.avg_latency));
}

TEST_F(SunstormLatencyCalculatorTest, WorkloadLatenciesCalculationTest) {
    std::vector<double> abort_rates = {0.1, 0.3};

    auto results = LatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    ASSERT_EQ(results.size(), 2);

    // Category 0: SR (succ = abort = 18 ms, rate = 0.1)
    EXPECT_EQ(results[0].category_index, 0);
    EXPECT_FALSE(results[0].is_saturated);
    EXPECT_DOUBLE_EQ(results[0].p25, 18.0);
    EXPECT_DOUBLE_EQ(results[0].p50, 18.0);
    EXPECT_NEAR(results[0].avg_latency, 20.0, 0.5); // 18 / 0.9 = 20

    // Category 1: MR (succ = abort = 118 ms, rate = 0.3)
    EXPECT_EQ(results[1].category_index, 1);
    EXPECT_FALSE(results[1].is_saturated);
    EXPECT_DOUBLE_EQ(results[1].p25, 118.0);
    EXPECT_DOUBLE_EQ(results[1].p50, 118.0);
    EXPECT_NEAR(results[1].avg_latency, 168.57, 1.0); // 118 / 0.7 = 168.57
}

TEST_F(SunstormLatencyCalculatorTest, TotalAbortLatencyCalculationInWorkloadTest) {
    // SR category
    EXPECT_DOUBLE_EQ(workload_->categories[0].first.total_abort_latency_ms, 18.0);
    // MR category
    EXPECT_DOUBLE_EQ(workload_->categories[1].first.total_abort_latency_ms, 118.0);
}

TEST_F(SunstormLatencyCalculatorTest, ExportLatenciesCsvTest) {
    fs::path temp_csv = fs::temp_directory_path() / "test_sunstorm_latency_results.csv";
    if (fs::exists(temp_csv)) {
        fs::remove(temp_csv);
    }

    std::vector<double> abort_rates = {0.0, 0.2};
    auto results = LatencyCalculator::CalculateWorkloadLatencies(*workload_, abort_rates, false);

    bool export_ok = LatencyCalculator::ExportLatenciesCsv(temp_csv.string(), workload_->name, results);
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

    EXPECT_TRUE(row0.find("test_sunstorm_workload,0,18,18,18,18,18,18,18") != std::string::npos);
    EXPECT_TRUE(row1.find("test_sunstorm_workload,1,") != std::string::npos);

    file.close();
    fs::remove(temp_csv);
}

TEST_F(SunstormLatencyCalculatorTest, SimulatorIntegrationTest) {
    Simulator simulator(*workload_);
    simulator.Run();

    auto latencies = simulator.ComputeOverallLatencies();
    ASSERT_EQ(latencies.size(), 2);

    fs::path temp_csv = fs::temp_directory_path() / "test_sunstorm_sim_latencies.csv";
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

// ---------------------------------------------------------------------------
// Read-only and write-only transactions: no disk time for the half they skip.
// ---------------------------------------------------------------------------

namespace {

/// read = compute = write = 6 ms, WRTT = 100 ms. Categories: RO SR, WO SR, RO MR, WO MR, RW SR.
Workload RoWoWorkload() {
    std::map<std::string, Table> tables;
    tables.emplace("Hot", Table(10000));
    Database db(3, std::move(tables));

    auto regional = [](uint32_t reads, uint32_t writes) {
        std::map<uint32_t, RegionAccessPattern> pats;
        pats[0] = RegionAccessPattern{reads, writes};
        return std::vector<std::shared_ptr<TxnTableDataAccessPattern>>{
            std::make_shared<RegionalTxnTableDataAccessPattern>("Hot", pats)};
    };
    auto global = [](uint32_t reads, uint32_t writes) {
        return std::vector<std::shared_ptr<TxnTableDataAccessPattern>>{
            std::make_shared<GlobalTxnTableDataAccessPattern>("Hot", reads, writes)};
    };
    std::vector<std::pair<TxnCategory, double>> cats = {
        {TxnCategory(0, regional(1, 0)), 0.2},
        {TxnCategory(0, regional(0, 1)), 0.2},
        {TxnCategory(0, global(3, 0)), 0.2},
        {TxnCategory(0, global(0, 3)), 0.2},
        {TxnCategory(0, regional(1, 1)), 0.2},
    };
    return Workload("ro_wo_test_wl", 20.0, cats, db, 100.0, 6.0, 6.0, 6.0, 1000.0, 42, true);
}

TEST(SunstormReadOnlyWriteOnly, CategoryFlags) {
    Workload wl = RoWoWorkload();
    EXPECT_TRUE(wl.categories[0].first.HasReads());
    EXPECT_FALSE(wl.categories[0].first.HasWrites());
    EXPECT_FALSE(wl.categories[1].first.HasReads());
    EXPECT_TRUE(wl.categories[1].first.HasWrites());
    EXPECT_TRUE(wl.categories[4].first.HasReads());
    EXPECT_TRUE(wl.categories[4].first.HasWrites());
}

TEST(SunstormReadOnlyWriteOnly, SingleAttemptLatencySkipsTheMissingDiskAccess) {
    Workload wl = RoWoWorkload();
    EXPECT_DOUBLE_EQ(wl.categories[0].first.total_abort_latency_ms, 12.0);   // RO SR: read + compute
    EXPECT_DOUBLE_EQ(wl.categories[1].first.total_abort_latency_ms, 12.0);   // WO SR: compute + write
    EXPECT_DOUBLE_EQ(wl.categories[2].first.total_abort_latency_ms, 112.0);  // RO MR: + WRTT
    EXPECT_DOUBLE_EQ(wl.categories[3].first.total_abort_latency_ms, 118.0);  // WO MR: still reads
    EXPECT_DOUBLE_EQ(wl.categories[4].first.total_abort_latency_ms, 18.0);   // RW SR unchanged
}

TEST(SunstormReadOnlyWriteOnly, JsonWorkloadGetsTheSameLatencies) {
    Json::Value root;
    std::stringstream ss(R"({
        "name": "ro_wo_json_wl", "min_simulation_duration_ms": 1000.0, "txn_per_second": 10.0,
        "WRTT_ms": 100.0, "read_time_ms": 6.0, "write_time_ms": 6.0, "compute_time_ms": 6.0,
        "num_regions": 3, "restart_aborted_txns": true,
        "tables": [ { "name": "Hot", "num_keys_per_region": 100 } ],
        "categories": [
            { "weight": 0.5, "home_region_id": 0, "access_patterns": [
                { "type": "global", "table_name": "Hot", "num_keys_to_read": 3, "num_keys_to_write": 0 } ] },
            { "weight": 0.5, "home_region_id": 0, "access_patterns": [
                { "type": "global", "table_name": "Hot", "num_keys_to_read": 3, "num_keys_to_write": 3 } ] }
        ]
    })");
    Json::CharReaderBuilder builder;
    std::string errs;
    ASSERT_TRUE(Json::parseFromStream(builder, ss, &root, &errs)) << errs;
    Workload wl = Workload::FromJson(root);
    EXPECT_DOUBLE_EQ(wl.categories[0].first.total_abort_latency_ms, 112.0);
    EXPECT_DOUBLE_EQ(wl.categories[1].first.total_abort_latency_ms, 118.0);
}

TEST(SunstormReadOnlyWriteOnly, SimulatorRunsAndReportsTheShorterLatencies) {
    Workload wl = RoWoWorkload();
    Simulator simulator(wl);
    simulator.Run();
    auto latencies = simulator.ComputeOverallLatencies();
    ASSERT_EQ(latencies.size(), 5u);
    // Low contention: no aborts, so every percentile is the single-attempt latency.
    EXPECT_DOUBLE_EQ(latencies[0].p50, 12.0);
    EXPECT_DOUBLE_EQ(latencies[1].p50, 12.0);
    EXPECT_DOUBLE_EQ(latencies[2].p50, 112.0);
    EXPECT_DOUBLE_EQ(latencies[3].p50, 118.0);
    EXPECT_DOUBLE_EQ(latencies[4].p50, 18.0);
}

}  // namespace

// ---------------------------------------------------------------------------
// Home region: Sunstorm parses the same field, through the same shared helper.
// ---------------------------------------------------------------------------

namespace {

const char* kSunstormWorkloadJson = R"({
    "name": "sunstorm_home_region_test_wl",
    "min_simulation_duration_ms": 1000.0,
    "txn_per_second": 100.0,
    "wrtt_ms": 100.0,
    "num_regions": 3,
    "restart_aborted_txns": false,
    "tables": [ { "name": "Hot", "num_keys_per_region": 100 } ],
    "categories": [
        {
            "weight": 1.0,
            "home_region_id": 0,
            "access_patterns": [
                { "type": "global", "table_name": "Hot",
                  "num_keys_to_read": 1, "num_keys_to_write": 1 }
            ]
        }
    ]
})";

Json::Value ParseSunstormJson(const std::string& text) {
    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errs;
    std::stringstream ss(text);
    EXPECT_TRUE(Json::parseFromStream(builder, ss, &root, &errs)) << errs;
    return root;
}

/// kSunstormWorkloadJson with the home-region field replaced by @p fields.
Json::Value SunstormJsonWithHomeRegionFields(const std::string& fields) {
    std::string json = std::string(kSunstormWorkloadJson);
    const std::string original = R"("home_region_id": 0,)";
    size_t pos = json.find(original);
    EXPECT_NE(pos, std::string::npos);
    json.replace(pos, original.size(), fields);
    return ParseSunstormJson(json);
}

TEST(SunstormHomeRegion, BothSupportedFormsLoad) {
    EXPECT_NO_THROW(Workload::FromJson(SunstormJsonWithHomeRegionFields(R"("home_region_id": 2,)")));
    EXPECT_NO_THROW(
        Workload::FromJson(SunstormJsonWithHomeRegionFields(R"("home_region_id": "random",)")));
}

/// Sunstorm never carried the old pair, but it reads the same field -- so it goes through the
/// same helper, and the stale spelling has to fail here too rather than be quietly ignored.
TEST(SunstormHomeRegion, TheOldBooleanSpellingIsRejected) {
    EXPECT_THROW(Workload::FromJson(SunstormJsonWithHomeRegionFields(
                     R"("home_region_id": 0, "is_random_home_region": true,)")),
                 std::runtime_error);
}

}  // namespace

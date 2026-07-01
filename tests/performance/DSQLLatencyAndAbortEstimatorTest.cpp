#include <gtest/gtest.h>
#include "DSQLLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>
#include <memory>

namespace performance {

// 1. Verify Matches() method of DSQLLatencyCategory matches correctly on distribution and locality,
// ignoring TransactionDataReplication.
TEST(DSQLLatencyAndAbortEstimatorTest, CategoryMatching) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1); // Use RW pattern to ensure they aren't merged
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_sr);
    TxnType txn_c(geo_c, access_pattern_mr);

    DSQLLatencyCategory category_a(txn_a);
    DSQLLatencyCategory category_c(txn_c);

    // category_a matches both txn_a and txn_b because they share distribution (SR) and locality (Home)
    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_TRUE(category_a.Matches(txn_b));
    EXPECT_FALSE(category_a.Matches(txn_c));

    // category_c matches txn_c
    EXPECT_TRUE(category_c.Matches(txn_c));
}

// 2. Verify that constructor throws on unknown/invalid category combinations.
TEST(DSQLLatencyAndAbortEstimatorTest, InvalidCategoryThrows) {
    TxnGeoCategory invalid_geo(TxnDataDistribution::SR, static_cast<TransactionLocality::Value>(99), TransactionDataReplication::SRR);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnType invalid_txn(invalid_geo, access_pattern);

    DSQLLatencyCategory invalid_category(invalid_txn);
    EXPECT_THROW({
        invalid_category.CalculateLatencies();
    }, std::invalid_argument);
}

// 3. Verify the math for calculated latency metrics in DSQLLatencyCategory
//
// Math Explanations:
// Base constants from performance::environment:
// - kInRegionTxnReadTimeMs = 6.0 ms (base_read_time_ms)
// - kComputeTimeMs = 6.0 ms (compute_time_ms)
// - kWRTTMs = 200.0 ms (WRTT)
//
// Success Latency Formula:
// success_latency = base_read_time_ms + compute_time_ms + 
//   (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count + t_durable_wrtt_count + t_ack_wrtt_count) * kWRTTMs
//
// Abort Latency Formula:
// abort_latency = base_read_time_ms + compute_time_ms + 
//   (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count + t_reject_wrtt_count) * kWRTTMs
//
// Overlap Time Formula:
// overlap_time = base_read_time_ms + compute_time_ms + (t_adjudicator_decide_wrtt_count * kWRTTMs)
TEST(DSQLLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // Case 1: SR - Home (Single-Region Home)
    // Timing multipliers: decide=0.0, aggregate=0.0, durable=1.0, ack=0.0, reject=0.0
    // success = 106 + 6 + (0.0 + 0.0 + 1.0 + 0.0) * 200 = 12 + 200 = 312.0 ms
    // abort   = 106 + 6 + (0.0 + 0.0 + 0.0) * 200 = 112.0 ms
    // overlap = 106 + 6 + (0.0 * 200) = 112.0 ms
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);
    DSQLLatencyCategory category_a(txn_a);
    category_a.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.success_latency_ptr)->kLatencyMs, 312.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.abort_latency_ptr)->kLatencyMs, 112.0);
    EXPECT_DOUBLE_EQ(category_a.overlap_time_ms, 112.0);

    // Case 2: MR - Remote (Multi-Region Remote)
    // Timing multipliers: decide=0.5, aggregate=0.5, durable=1.0, ack=0.5, reject=0.5
    // success = 106 + 6 + (0.5 + 0.5 + 1.0 + 0.5) * 200 = 12 + 2.5 * 200 = 612.0 ms
    // abort   = 106 + 6 + (0.5 + 0.5 + 0.5) * 200 = 12 + 1.5 * 200 = 412.0 ms
    // overlap = 106 + 6 + (0.5 * 200) = 12 + 100 = 212.0 ms
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_c(geo_c, access_pattern_mr);
    DSQLLatencyCategory category_c(txn_c);
    category_c.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.success_latency_ptr)->kLatencyMs, 612.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.abort_latency_ptr)->kLatencyMs, 412.0);
    EXPECT_DOUBLE_EQ(category_c.overlap_time_ms, 212.0);
}

// 3. Verify the math for calculated latency metrics in DSQLLatencyCategory
// Same as above, but without the read time.
TEST(DSQLLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies_WO) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // Case 1: SR - Home (Single-Region Home)
    // Timing multipliers: decide=0.0, aggregate=0.0, durable=1.0, ack=0.0, reject=0.0
    // success = 0 + 6 + (0.0 + 0.0 + 1.0 + 0.0) * 200 = 12 + 200 = 206.0 ms
    // abort   = 0 + 6 + (0.0 + 0.0 + 0.0) * 200 = 6.0 ms
    // overlap = 0 + 6 + (0.0 * 200) = 6.0 ms
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);
    DSQLLatencyCategory category_a(txn_a);
    category_a.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.success_latency_ptr)->kLatencyMs, 206.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.abort_latency_ptr)->kLatencyMs, 6.0);
    EXPECT_DOUBLE_EQ(category_a.overlap_time_ms, 6.0);

    // Case 2: MR - Remote (Multi-Region Remote)
    // Timing multipliers: decide=0.5, aggregate=0.5, durable=1.0, ack=0.5, reject=0.5
    // success = 0 + 6 + (0.5 + 0.5 + 1.0 + 0.5) * 200 = 12 + 2.5 * 200 = 506.0 ms
    // abort   = 0 + 6 + (0.5 + 0.5 + 0.5) * 200 = 12 + 1.5 * 200 = 306.0 ms
    // overlap = 0 + 6 + (0.5 * 200) = 12 + 100 = 106.0 ms
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_c(geo_c, access_pattern_mr);
    DSQLLatencyCategory category_c(txn_c);
    category_c.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.success_latency_ptr)->kLatencyMs, 506.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.abort_latency_ptr)->kLatencyMs, 306.0);
    EXPECT_DOUBLE_EQ(category_c.overlap_time_ms, 106.0);
}

// 4. Verify GetAbortProbability math
//
// Math Explanation:
// overlap_time_seconds = overlap_time_ms / 1000.0
// abort_rate = 1.0 - (1.0 - Pcon)^(overlap_time_seconds * THR)
//
// For SR - Home (category_a):
// - overlap_time_ms = 112.0 ms -> overlap_time_seconds = 0.112
// - Pcon = 0.05
// - THR = 10.0
// abort_rate = 1.0 - (1.0 - 0.05)^(0.112 * 10.0) = 1.0 - 0.95^1.12
TEST(DSQLLatencyAndAbortEstimatorTest, GetAbortProbabilityMath) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);
    DSQLLatencyCategory category_a(txn_a);
    category_a.CalculateLatencies();

    double expected_abort_rate = 1.0 - std::pow(0.95, 1.12);
    EXPECT_NEAR(category_a.GetAbortProbability(0.05, 10.0), expected_abort_rate, 1e-6);
}

// 5. Verify the estimator correctly precomputes, caches, and retrieves correct latencies and abort rates.
TEST(DSQLLatencyAndAbortEstimatorTest, EstimatorCachingAndRetrieval) {
    DBSize db_size(3, 100);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_type_a(geo_a, access_pattern_sr);
    TxnType txn_type_b(geo_b, access_pattern_sr);
    TxnType txn_type_c(geo_c, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.3},
        {txn_type_b, 0.3},
        {txn_type_c, 0.4}
    };
    Workload workload(100, txn_types);

    DSQLLatencyAndAbortEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // Verify caching: txn_type_a and txn_type_b must share the exact same precomputed latency pointer
    // because they map to the same DSQLLatencyCategory (SR, Home).
    EXPECT_EQ(success_latencies[0], success_latencies[1]);
    EXPECT_EQ(abort_latencies[0], abort_latencies[1]);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), abort_rates[1]->GetRate(0));

    // Verify different categories: txn_type_c (MR, Remote) must have a different latency pointer.
    EXPECT_NE(success_latencies[0], success_latencies[2]);
    EXPECT_NE(abort_latencies[0], abort_latencies[2]);
    EXPECT_NE(abort_rates[0], abort_rates[2]);

    // Verify retrieved latency values
    auto const_lat_succ_a = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[0]);
    auto const_lat_succ_c = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[2]);
    auto const_lat_abort_a = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[0]);
    auto const_lat_abort_c = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[2]);

    ASSERT_NE(const_lat_succ_a, nullptr);
    ASSERT_NE(const_lat_succ_c, nullptr);
    ASSERT_NE(const_lat_abort_a, nullptr);
    ASSERT_NE(const_lat_abort_c, nullptr);

    EXPECT_DOUBLE_EQ(const_lat_succ_a->kLatencyMs, 312.0);
    EXPECT_DOUBLE_EQ(const_lat_succ_c->kLatencyMs, 612.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_a->kLatencyMs, 112.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_c->kLatencyMs, 412.0);

    // Verify retrieved abort rates (should all be 0.0 as default for DSQL static evaluation)
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.0);
}

// 6. Verify that read-only, write-only, and read-write flags are correctly parsed from data access patterns.
TEST(DSQLLatencyAndAbortEstimatorTest, AccessPatternParsing) {
    auto read_only_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 0);
    auto write_only_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 3);
    auto read_write_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 3);

    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);

    // Case 1: Read-only transaction
    auto read_only_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, read_only_pattern, read_only_pattern);
    TxnType read_only_txn(geo_sr, read_only_access);
    DSQLLatencyCategory cat_ro(read_only_txn);
    EXPECT_EQ(cat_ro.access_type, TxnAccessType::RO);

    // Case 2: Write-only transaction
    auto write_only_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, write_only_pattern, write_only_pattern);
    TxnType write_only_txn(geo_sr, write_only_access);
    DSQLLatencyCategory cat_wo(write_only_txn);
    EXPECT_EQ(cat_wo.access_type, TxnAccessType::WO);

    // Case 3: Read-write transaction
    auto read_write_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, read_write_pattern, read_write_pattern);
    TxnType read_write_txn(geo_sr, read_write_access);
    DSQLLatencyCategory cat_rw(read_write_txn);
    EXPECT_EQ(cat_rw.access_type, TxnAccessType::RW);
}

// 7. Verify that all RO transactions are considered equivalent regardless of distribution and locality
TEST(DSQLLatencyAndAbortEstimatorTest, ROTransactionsEquivalence) {
    auto ro_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 0); // RO
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, ro_pattern, ro_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_mr);

    DSQLLatencyCategory cat_a(txn_a);
    DSQLLatencyCategory cat_b(txn_b);
    cat_a.CalculateLatencies();
    cat_b.CalculateLatencies();

    // Latency should only include read time (106.0 ms) and compute time (6.0 ms)
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.success_latency_ptr)->kLatencyMs, 112.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.success_latency_ptr)->kLatencyMs, 112.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(cat_a.overlap_time_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_b.overlap_time_ms, 0.0);

    // Verify GetAbortProbability returns 0.0
    EXPECT_DOUBLE_EQ(cat_a.GetAbortProbability(0.05, 10.0), 0.0);
    EXPECT_DOUBLE_EQ(cat_b.GetAbortProbability(0.05, 10.0), 0.0);

    // Should be equal and equivalent because both are RO
    EXPECT_TRUE(cat_a == cat_b);
    EXPECT_FALSE(cat_a < cat_b);
    EXPECT_FALSE(cat_b < cat_a);
    EXPECT_TRUE(cat_a.Matches(txn_b));
    EXPECT_TRUE(cat_b.Matches(txn_a));
}

}

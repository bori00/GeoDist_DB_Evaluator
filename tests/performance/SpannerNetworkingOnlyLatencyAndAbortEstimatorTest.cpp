#include <gtest/gtest.h>
#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>
#include <memory>

namespace performance {

// 1. Verify Matches() method of SpannerNetworkingOnlyLatencyCategory matches correctly
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, CategoryMatching) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnGeoCategory geo_d(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_sr);
    TxnType txn_c(geo_c, access_pattern_sr);
    TxnType txn_d(geo_d, access_pattern_mr);

    SpannerNetworkingOnlyLatencyCategory category_a(txn_a);
    SpannerNetworkingOnlyLatencyCategory category_c(txn_c);

    // category_a matches txn_a but
    // not txn_b because data replication differs (SRR vs MRR), and
    // not txn_c because locality differs
    // not txn_d because data distribution differs
    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_FALSE(category_a.Matches(txn_b));
    EXPECT_FALSE(category_a.Matches(txn_c));
    EXPECT_FALSE(category_a.Matches(txn_d));

    // category_c matches txn_c
    EXPECT_TRUE(category_c.Matches(txn_c));
}

// 2. Verify that invalid category combinations throw std::invalid_argument when calculated.
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, InvalidCategoryThrows) {
    TxnGeoCategory invalid_geo(TxnDataDistribution::SR, static_cast<TransactionLocality::Value>(99), TransactionDataReplication::SRR);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnType invalid_txn(invalid_geo, access_pattern);

    SpannerNetworkingOnlyLatencyCategory invalid_category(invalid_txn);
    EXPECT_THROW({
        invalid_category.CalculateLatencies();
    }, std::invalid_argument);
}

// 3. Verify the math for calculated latency metrics in SpannerNetworkingOnlyLatencyCategory
//
// Math Explanations:
// Base constants from performance::environment:
// - kInRegionTxnReadTimeMs = 6.0 ms (base_read_time_ms)
// - kComputeTimeMs = 6.0 ms (compute_time_ms)
// - kWRTTMs = 200.0 ms (WRTT)
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // Case 1: SRR - SR - Home
    // Phases (p1, p2, p3, p4) = (0.0, 0.0, 0.0, 0.0) -> (6.0, 6.0, 6.0, 0.0)
    // success = 6 + 6 + 6 + 0 = 18.0 ms
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);
    SpannerNetworkingOnlyLatencyCategory category_a(txn_a);
    category_a.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.success_latency_ptr)->kLatencyMs, 18.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_a.abort_latency_ptr)->kLatencyMs, 18.0);

    // Case 2: MRR - MR - Remote
    // Phases (p1, p2, p3, p4) = (0.5, 1.0, 3.0, 0.0) -> (100.0, 206.0, 600.0, 0.0)
    // success = 100.0 + 206.0 + 600.0 + 0.0 = 906.0 ms
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_c(geo_c, access_pattern_mr);
    SpannerNetworkingOnlyLatencyCategory category_c(txn_c);
    category_c.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.success_latency_ptr)->kLatencyMs, 906.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_c.abort_latency_ptr)->kLatencyMs, 906.0);

    // Case 3: SRR - SR-MR - Remote (read = SR, write = MR)
    // Phases (p1, p2, p3, p4) = (0.0, 0.5, 1.0, 0.0) -> (6.0, 106.0, 200.0, 0.0)
    // success = 6.0 + 106.0 + 200.0 = 312.0 ms
    TxnGeoCategory geo_d(TxnDataDistribution(TxnDataDistribution::SR, TxnDataDistribution::MR), TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_d(geo_d, access_pattern_mr);
    SpannerNetworkingOnlyLatencyCategory category_d(txn_d);
    category_d.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_d.success_latency_ptr)->kLatencyMs, 312.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_d.abort_latency_ptr)->kLatencyMs, 312.0);

    // Case 4: SRR - MR-SR - Remote (read = MR, write = SR)
    // Phases (p1, p2, p3, p4) = (0.5, 0.5, 0.5, 0.0) -> (100.0, 106.0, 100.0, 0.0)
    // success = 100.0 + 106.0 + 100.0 = 306.0 ms
    TxnGeoCategory geo_e(TxnDataDistribution(TxnDataDistribution::MR, TxnDataDistribution::SR), TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_e(geo_e, access_pattern_sr);
    SpannerNetworkingOnlyLatencyCategory category_e(txn_e);
    category_e.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_e.success_latency_ptr)->kLatencyMs, 306.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_e.abort_latency_ptr)->kLatencyMs, 306.0);

    // Case 5: MRR - SR - Remote (read = SR, write = SR)
    // Phases (p1, p2, p3, p4) = (0.0, 0.0, 2.5, 0.0) -> (6.0, 6.0, 500.0, 0.0)
    // success = 6.0 + 6.0 + 500.0 = 512.0 ms
    TxnGeoCategory geo_f(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_f(geo_f, access_pattern_sr);
    SpannerNetworkingOnlyLatencyCategory category_f(txn_f);
    category_f.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_f.success_latency_ptr)->kLatencyMs, 512.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(category_f.abort_latency_ptr)->kLatencyMs, 512.0);
}


// 5. Verify the estimator correctly precomputes, caches, and retrieves correct latencies and abort rates.
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, EstimatorCachingAndRetrieval) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_type_a(geo_a, access_pattern_sr);
    TxnType txn_type_b(geo_b, access_pattern_sr);
    TxnType txn_type_c(geo_c, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.3},
        {txn_type_b, 0.3},
        {txn_type_c, 0.4}
    };
    Workload workload(100, txn_types);

    SpannerNetworkingOnlyLatencyAndAbortEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // Verify caching: txn_type_a and txn_type_b must share the exact same precomputed latency pointer
    EXPECT_EQ(success_latencies[0], success_latencies[1]);
    EXPECT_EQ(abort_latencies[0], abort_latencies[1]);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), abort_rates[1]->GetRate(0));

    // Verify different categories: txn_type_c (MR, Remote, MRR) must have a different latency pointer.
    EXPECT_NE(success_latencies[0], success_latencies[2]);
    EXPECT_NE(abort_latencies[0], abort_latencies[2]);
    EXPECT_NE(abort_rates[0], abort_rates[2]);

    // Verify retrieved latency values
    auto const_lat_succ_a = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[0]);
    auto const_lat_succ_c = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[2]);

    ASSERT_NE(const_lat_succ_a, nullptr);
    ASSERT_NE(const_lat_succ_c, nullptr);

    EXPECT_DOUBLE_EQ(const_lat_succ_a->kLatencyMs, 18.0);
    EXPECT_DOUBLE_EQ(const_lat_succ_c->kLatencyMs, 906.0);

    // Verify retrieved abort rates (should all be 0.0 as default for SpannerNetworkingOnly static evaluation)
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.0);
}

// 6. Verify that read-only, write-only, and read-write flags are correctly parsed from data access patterns.
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, AccessPatternParsing) {
    auto read_only_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 0);
    auto write_only_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 3);
    auto read_write_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 3);

    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);

    // Case 1: Read-only transaction
    auto read_only_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, read_only_pattern, read_only_pattern);
    TxnType read_only_txn(geo_sr, read_only_access);
    SpannerNetworkingOnlyLatencyCategory cat_ro(read_only_txn);
    EXPECT_EQ(cat_ro.access_type, TxnAccessType::RO);

    // Case 2: Write-only transaction
    auto write_only_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, write_only_pattern, write_only_pattern);
    TxnType write_only_txn(geo_sr, write_only_access);
    SpannerNetworkingOnlyLatencyCategory cat_wo(write_only_txn);
    EXPECT_EQ(cat_wo.access_type, TxnAccessType::WO);

    // Case 3: Read-write transaction
    auto read_write_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, read_write_pattern, read_write_pattern);
    TxnType read_write_txn(geo_sr, read_write_access);
    SpannerNetworkingOnlyLatencyCategory cat_rw(read_write_txn);
    EXPECT_EQ(cat_rw.access_type, TxnAccessType::RW);
}

// 7. Verify that all RO transactions are considered equivalent regardless of distribution, locality, replication
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, ROTransactionsLatencyAndOrdering) {
    auto ro_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 0); // RO
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, ro_pattern, ro_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_mr);
    TxnType txn_c(geo_c, access_pattern_sr);

    SpannerNetworkingOnlyLatencyCategory cat_a(txn_a);
    SpannerNetworkingOnlyLatencyCategory cat_b(txn_b);
    SpannerNetworkingOnlyLatencyCategory cat_c(txn_c);
    cat_a.CalculateLatencies();
    cat_b.CalculateLatencies();
    cat_c.CalculateLatencies();

    // SR, Home -> 0 WRTT: Latency = 12.0 ms
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.success_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.abort_latency_ptr)->kLatencyMs, 0.0);

    // MR, Remote -> 0.5 WRTT: Latency = 112.0 ms
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.success_latency_ptr)->kLatencyMs, 112.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.abort_latency_ptr)->kLatencyMs, 0.0);

    // SR, Remote -> 1 WRTT: Latency = 212.0 ms
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_c.success_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_c.abort_latency_ptr)->kLatencyMs, 0.0);


    // Should not be equivalent because their geo-properties differ
    EXPECT_FALSE(cat_a == cat_b);
    EXPECT_TRUE(cat_a < cat_b); // SR (0) < MR (1)
    EXPECT_FALSE(cat_b < cat_a);
    EXPECT_FALSE(cat_a.Matches(txn_b));
    EXPECT_TRUE(cat_a.Matches(txn_a));
}

// 7. Verify that Spanner cares about both the read and write values of TxnDataDistribution
TEST(SpannerNetworkingOnlyLatencyAndAbortEstimatorTest, SpannerCaresAboutBothReadAndWriteDistribution) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // geo_a: read = SR, write = MR
    TxnGeoCategory geo_a(TxnDataDistribution(TxnDataDistribution::SR, TxnDataDistribution::MR), TransactionLocality::Remote, TransactionDataReplication::SRR);
    // geo_b: read = MR, write = MR
    TxnGeoCategory geo_b(TxnDataDistribution(TxnDataDistribution::MR, TxnDataDistribution::MR), TransactionLocality::Remote, TransactionDataReplication::SRR);
    // geo_c: read = SR, write = SR
    TxnGeoCategory geo_c(TxnDataDistribution(TxnDataDistribution::SR, TxnDataDistribution::SR), TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_mr);
    TxnType txn_b(geo_b, access_pattern_mr);
    TxnType txn_c(geo_c, access_pattern_sr);

    SpannerNetworkingOnlyLatencyCategory cat_a(txn_a);
    SpannerNetworkingOnlyLatencyCategory cat_b(txn_b);
    SpannerNetworkingOnlyLatencyCategory cat_c(txn_c);

    // cat_a and cat_b should not be equal because they have different read distributions (SR vs MR)
    EXPECT_FALSE(cat_a == cat_b);
    EXPECT_TRUE(cat_a < cat_b);
    EXPECT_FALSE(cat_b < cat_a);

    // cat_a and cat_c should not be equal because they have different write distributions (MR vs SR)
    EXPECT_FALSE(cat_a == cat_c);
}

}

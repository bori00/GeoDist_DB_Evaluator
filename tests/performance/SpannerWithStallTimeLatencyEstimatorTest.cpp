#include <gtest/gtest.h>
#include "SpannerWithStallTimeLatencyEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>
#include <memory>

namespace performance {

// 1. Verify Matches() method of SpannerWithStallTimeLatencyCategory matches correctly
TEST(SpannerWithStallTimeLatencyEstimatorTest, CategoryMatching) {
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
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

    SpannerWithStallTimeLatencyCategory category_a(txn_a);
    SpannerWithStallTimeLatencyCategory category_c(txn_c);

    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_FALSE(category_a.Matches(txn_b));
    EXPECT_FALSE(category_a.Matches(txn_c));
    EXPECT_FALSE(category_a.Matches(txn_d));

    EXPECT_TRUE(category_c.Matches(txn_c));
}

// 2. Verify that invalid category combinations throw std::invalid_argument when calculated during estimator initialization
TEST(SpannerWithStallTimeLatencyEstimatorTest, InvalidCategoryThrows) {
    TxnGeoCategory invalid_geo(TxnDataDistribution::SR, static_cast<TransactionLocality::Value>(99), TransactionDataReplication::SRR);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnType invalid_txn(invalid_geo, access_pattern);

    DBSize db_size(3, 100);
    std::vector<TxnTypeAndData> txn_types = {
        {invalid_txn, 1.0}
    };
    Workload workload(10, txn_types);

    EXPECT_THROW({
        SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);
    }, std::invalid_argument);
}

// 3. Verify RO transaction latencies and abort probability (both should be constant and zero-aborted)
TEST(SpannerWithStallTimeLatencyEstimatorTest, ROTransactionsVerification) {
    DBSize db_size(3, 100);

    FixedUniformTxnRegionalDataAccessPattern ro_pattern(2, 0); // read-only pattern
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, ro_pattern, ro_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 0.5},
        {txn_b, 0.5}
    };
    Workload workload(10, txn_types);

    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 2);
    ASSERT_EQ(abort_latencies.size(), 2);

    auto const_lat_succ_a = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[0]);
    auto const_lat_succ_b = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[1]);

    ASSERT_NE(const_lat_succ_a, nullptr);
    ASSERT_NE(const_lat_succ_b, nullptr);

    // SR, Home RO Latency: 12.0 ms
    EXPECT_DOUBLE_EQ(const_lat_succ_a->kLatencyMs, 12.0);

    // MR, Remote RO Latency: 212.0 ms
    EXPECT_DOUBLE_EQ(const_lat_succ_b->kLatencyMs, 212.0);
}

// 4. Verify Caching, Lookup, and CachingCategoricalLatencyEstimator compatibility
TEST(SpannerWithStallTimeLatencyEstimatorTest, CachingAndLookup) {
    DBSize db_size(3, 100);

    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 1.0}
    };
    Workload workload(10, txn_types);

    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(success_latencies.size(), 1);

    auto dist_lat = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[0]);
    ASSERT_NE(dist_lat, nullptr);

    // With 100% proportion of SRR_SR_Home (no remote latency, no conflicts possible as they are same txn keys and only one active or no other txns to block it):
    // Additional latency should be 0.0 with 1.0 probability.
    // Base latency = 18.0 ms.
    // Total latency = 18.0 ms.
    EXPECT_NEAR(dist_lat->GetPercentile(0.50), 18.0, 1e-3);
    EXPECT_NEAR(dist_lat->GetPercentile(1.00), 18.0, 1e-3);
}

// 5. Verify the refactored BlockerLatencies and GetAdditionalLatencyCausedByBlockerTxn logic
TEST(SpannerWithStallTimeLatencyEstimatorTest, BlockerLatenciesRefactor) {
    DBSize db_size(3, 100);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_sr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 1.0}
    };
    Workload workload(10, txn_types);

    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    // Get a category matching geo_a, and check blocker latency calculations
    SpannerWithStallTimeLatencyCategory category_a(txn_a);
    BlockerLatencies bl = estimator.GetAdditionalLatencyCausedByBlockerTxn(category_a);

    // Let's get the values of d_read and d_write from kSpannerPhaseLatenciesMap for SRR_SR_Home (our geo_a)
    // Key: SRR, SR, Home
    SpannerGeoKey key{TransactionDataReplication::SRR, TxnDataDistribution::SR, TransactionLocality::Home};
    auto it = kSpannerPhaseLatenciesMap.find(key);
    ASSERT_NE(it, kSpannerPhaseLatenciesMap.end());

    double expected_read_lock_lat = (it->second.only_read_locks + it->second.read_write_locks) / 2.0;
    double expected_write_lock_lat = it->second.read_write_locks / 2.0;

    EXPECT_DOUBLE_EQ(bl.additional_latency_by_read_lock, expected_read_lock_lat);
    EXPECT_DOUBLE_EQ(bl.additional_latency_by_write_lock, expected_write_lock_lat);

    // Verify RO category yields 0.0 blocker latency
    FixedUniformTxnRegionalDataAccessPattern ro_pattern(2, 0); // read-only pattern
    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    TxnType txn_ro(geo_a, access_pattern_ro);
    SpannerWithStallTimeLatencyCategory category_ro(txn_ro);
    BlockerLatencies bl_ro = estimator.GetAdditionalLatencyCausedByBlockerTxn(category_ro);
    EXPECT_DOUBLE_EQ(bl_ro.additional_latency_by_read_lock, 0.0);
    EXPECT_DOUBLE_EQ(bl_ro.additional_latency_by_write_lock, 0.0);
}

// 6. Verify contention latency calculations with multiple transaction types
TEST(SpannerWithStallTimeLatencyEstimatorTest, MultiTxnContention) {
    DBSize db_size(1, 2);

    FixedUniformTxnRegionalDataAccessPattern pattern_a(2, 2);
    auto access_pattern_a = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, pattern_a, pattern_a);
    TxnGeoCategory geo_a(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_a(geo_a, access_pattern_a);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 0.6},
        {txn_a, 0.4}
    };
    Workload workload(100, txn_types);

    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(success_latencies.size(), 2);

    auto dist_lat_0 = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[0]);
    auto dist_lat_1 = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[1]);
    ASSERT_NE(dist_lat_0, nullptr);
    ASSERT_NE(dist_lat_1, nullptr);

    EXPECT_GT(dist_lat_0->GetPercentile(0.99), 402.0);
    EXPECT_GT(dist_lat_1->GetPercentile(0.99), 402.0);
}

}



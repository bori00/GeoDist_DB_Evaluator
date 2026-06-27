#include <gtest/gtest.h>
#include "DSQLLatencyEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>

namespace performance {

// Helper to set up test TxnTypes and categories
struct DSQLLatencyTestHelper {
    static TxnType CreateTxnType(TxnDataDistribution::Value dist, TransactionLocality::Value loc, TransactionDataReplication::Value rep) {
        TxnGeoCategory geo(dist, loc, rep);
        FixedUniformTxnRegionalDataAccessPattern reg_pattern(0, 0);
        if (dist == TxnDataDistribution::SR) {
            TxnHomeRemoteRegionDataAccessPattern access_pattern(1, 0, reg_pattern, reg_pattern);
            return TxnType(geo, access_pattern);
        } else {
            TxnHomeRemoteRegionDataAccessPattern access_pattern(1, 1, reg_pattern, reg_pattern);
            return TxnType(geo, access_pattern);
        }
    }
};

// 1. Verify Matches() method of DSQLLatencyCategory matches correctly on distribution and locality,
// ignoring TransactionDataReplication.
TEST(DSQLLatencyEstimatorTest, CategoryMatching) {
    TxnType txn_a = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_b = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_c = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    DSQLLatencyCategory category_a(txn_a.kTxnGeoCategory);
    DSQLLatencyCategory category_c(txn_c.kTxnGeoCategory);

    // category_a matches both txn_a and txn_b because they share distribution (SR) and locality (Home)
    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_TRUE(category_a.Matches(txn_b));
    EXPECT_FALSE(category_a.Matches(txn_c));

    // category_c matches txn_c
    EXPECT_TRUE(category_c.Matches(txn_c));
}

// 2. Verify that constructor throws on unknown/invalid category combinations.
TEST(DSQLLatencyEstimatorTest, InvalidCategoryThrows) {
    TxnGeoCategory invalid_geo(static_cast<TxnDataDistribution::Value>(99), static_cast<TransactionLocality::Value>(99), TransactionDataReplication::SRR);
    EXPECT_THROW({
        DSQLLatencyCategory invalid_category(invalid_geo);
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
TEST(DSQLLatencyEstimatorTest, PrecomputedCategoryLatencies) {
    // Case 1: SR - Home (Single-Region Home)
    // Timing multipliers: decide=0.0, aggregate=0.0, durable=1.0, ack=0.0, reject=0.0
    // success = 6 + 6 + (0.0 + 0.0 + 1.0 + 0.0) * 200 = 12 + 200 = 212.0 ms
    // abort   = 6 + 6 + (0.0 + 0.0 + 0.0) * 200 = 12.0 ms
    // overlap = 6 + 6 + (0.0 * 200) = 12.0 ms
    TxnType txn_a = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    DSQLLatencyCategory category_a(txn_a.kTxnGeoCategory);

    EXPECT_DOUBLE_EQ(category_a.success_latency_ms, 212.0);
    EXPECT_DOUBLE_EQ(category_a.abort_latency_ms, 12.0);
    EXPECT_DOUBLE_EQ(category_a.overlap_time_ms, 12.0);

    // Case 2: MR - Remote (Multi-Region Remote)
    // Timing multipliers: decide=0.5, aggregate=0.5, durable=1.0, ack=0.5, reject=0.5
    // success = 6 + 6 + (0.5 + 0.5 + 1.0 + 0.5) * 200 = 12 + 2.5 * 200 = 512.0 ms
    // abort   = 6 + 6 + (0.5 + 0.5 + 0.5) * 200 = 12 + 1.5 * 200 = 312.0 ms
    // overlap = 6 + 6 + (0.5 * 200) = 12 + 100 = 112.0 ms
    TxnType txn_c = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    DSQLLatencyCategory category_c(txn_c.kTxnGeoCategory);

    EXPECT_DOUBLE_EQ(category_c.success_latency_ms, 512.0);
    EXPECT_DOUBLE_EQ(category_c.abort_latency_ms, 312.0);
    EXPECT_DOUBLE_EQ(category_c.overlap_time_ms, 112.0);
}

// 4. Verify GetAbortProbability math
//
// Math Explanation:
// overlap_time_seconds = overlap_time_ms / 1000.0
// abort_rate = 1.0 - (1.0 - Pcon)^(overlap_time_seconds * THR)
//
// For SR - Home (category_a):
// - overlap_time_ms = 12.0 ms -> overlap_time_seconds = 0.012
// - prob-ww_conflict = 0.05
// - txn_per_second = 10.0
// - txns committed since this transactions started: 0.012 * 10 = 0.12
// abort_rate = 1.0 - (1.0 - 0.05)^12 = 1.0 - 0.95^0.12
TEST(DSQLLatencyEstimatorTest, GetAbortProbabilityMath) {
    TxnType txn_a = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    DSQLLatencyCategory category_a(txn_a.kTxnGeoCategory);

    double expected_abort_rate = 1.0 - std::pow(0.95, 0.12);
    EXPECT_NEAR(category_a.GetAbortProbability(0.05, 10.0), expected_abort_rate, 1e-6);
}

// 5. Verify the estimator correctly precomputes, caches, and retrieves correct latencies.
TEST(DSQLLatencyEstimatorTest, EstimatorCachingAndRetrieval) {
    DBSize db_size(3, 100);

    TxnType txn_type_a = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_type_b = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type_c = DSQLLatencyTestHelper::CreateTxnType(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.3},
        {txn_type_b, 0.3},
        {txn_type_c, 0.4}
    };
    Workload workload(100, txn_types);

    DSQLLatencyEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);

    // Verify caching: txn_type_a and txn_type_b must share the exact same precomputed latency pointer
    // because they map to the same DSQLLatencyCategory (SR, Home).
    EXPECT_EQ(success_latencies[0], success_latencies[1]);
    EXPECT_EQ(abort_latencies[0], abort_latencies[1]);

    // Verify different categories: txn_type_c (MR, Remote) must have a different latency pointer.
    EXPECT_NE(success_latencies[0], success_latencies[2]);
    EXPECT_NE(abort_latencies[0], abort_latencies[2]);

    // Verify retrieved latency values
    auto const_lat_succ_a = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[0]);
    auto const_lat_succ_c = std::dynamic_pointer_cast<ConstantLatency>(success_latencies[2]);
    auto const_lat_abort_a = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[0]);
    auto const_lat_abort_c = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[2]);

    ASSERT_NE(const_lat_succ_a, nullptr);
    ASSERT_NE(const_lat_succ_c, nullptr);
    ASSERT_NE(const_lat_abort_a, nullptr);
    ASSERT_NE(const_lat_abort_c, nullptr);

    EXPECT_DOUBLE_EQ(const_lat_succ_a->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(const_lat_succ_c->kLatencyMs, 512.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_a->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_c->kLatencyMs, 312.0);
}

}

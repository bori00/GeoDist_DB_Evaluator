#include <gtest/gtest.h>
#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>
#include <vector>

namespace performance {

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, TakeOverNetworkingValues) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);

    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo_local_srr, access_pattern_ro, "RO-Local");
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.5},
        {txn_rw, 0.5}
    };
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    CockroachNetworkingOnlyLatencyAndAbortEstimator net_estimator(db_size, *workload);
    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);

    auto net_success = net_estimator.GetSuccessLatencyForTransactionTypes();
    auto net_abort = net_estimator.GetAbortLatencyForTransactionTypes();
    auto net_abort_rate = net_estimator.GetAbortRateForTransactionTypes();

    auto cc_success = cc_estimator.GetSuccessLatencyForTransactionTypes();
    auto cc_abort = cc_estimator.GetAbortLatencyForTransactionTypes();
    auto cc_abort_rate = cc_estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(cc_success.size(), 2);
    ASSERT_EQ(cc_abort.size(), 2);
    ASSERT_EQ(cc_abort_rate.size(), 2);

    for (size_t i = 0; i < 2; ++i) {
        EXPECT_DOUBLE_EQ(cc_success[i]->GetAverage(), net_success[i]->GetAverage());
        EXPECT_DOUBLE_EQ(cc_abort[i]->GetAverage(), net_abort[i]->GetAverage());
        EXPECT_DOUBLE_EQ(cc_abort_rate[i]->GetRate(0), net_abort_rate[i]->GetRate(0));
    }
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetStallTimeDistributionForWaitingForWriteIntentTest_NoContention) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo_local_srr, access_pattern_ro, "RO-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_ro, 1.0} };
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(150.0, LockToAcquire::READ, txn_ro);
    
    EXPECT_DOUBLE_EQ(dist.GetAverage(), 0.0);
    ASSERT_EQ(dist.GetDistribution().size(), 1);
    EXPECT_DOUBLE_EQ(dist.GetDistribution()[0].value, 0.0);
    EXPECT_DOUBLE_EQ(dist.GetDistribution()[0].prob, 1.0);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetStallTimeDistributionForWaitingForWriteIntentTest_WithContention) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    // 1000 txns/second to ensure some concurrent transaction count
    auto workload = std::make_shared<Workload>(1000, txn_types);
    // Tiny database size (size 1) to ensure high conflict probability
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, LockToAcquire::WRITE, txn_rw);

    EXPECT_GT(dist.GetAverage(), 0.0);
    
    bool found_positive_stall = false;
    for (const auto& vp : dist.GetDistribution()) {
        if (vp.value > 0.0 && vp.prob > 0.0) {
            found_positive_stall = true;
        }
    }
    EXPECT_TRUE(found_positive_stall);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetStallTimeDistributionForWaitingForWriteIntentTest_WithContentionExactValue) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, LockToAcquire::WRITE, txn_rw);

    // With since_txn_start_ms = 8.0:
    // - real_min_start_time = 8 - 12 - 6 = -10
    //   (where 12 is time_to_write_intent [no_contention_phase_1 (6ms) + read_timestamp_marked (6ms)],
    //    and 6 is write_intent_stage_length_ms [write_intent_stored (6ms)])
    // - real_max_start_time = 8 - 12 = -4
    // - for clock_error = 0.0:
    //   with_error_min = -10, with_error_max = -4
    //   fraction = 1.0
    //   stall_time = (1 - 1 + 1/2) * 6 = 3.0 ms
    //   scenario_prob = 0.35 * 1.0 = 0.35
    //   stalling count = 6 * 0.35 = 2.1
    //   stall_prob = 1 - (1 - conflict_prob)^stalling_count = 1 - (1 - 1.0)^2.1 = 1.0
    //   (where conflict_prob = 1.0 is the WW conflict probability because both stalled and blocker
    //    transactions are of type txn_rw writing to a single-key database of size 1)
    // - for clock_error = 5.0:
    //   with_error_min = -5, with_error_max = 1
    //   fraction = 5 / 6
    //   stall_time = (1 - 5/6 + 5/12) * 6 = 3.5 ms
    //   scenario_prob = 0.3 * (5/6) = 0.25
    //   stalling count = 6 * 0.25 = 1.5
    //   stall_prob = 1 - (1 - conflict_prob)^stalling_count = 1 - (1 - 1.0)^1.5 = 1.0
    //   (where conflict_prob = 1.0 is the WW conflict probability as explained above)
    // - other clock errors (>= 10.0) yield with_error_min >= 0, so they are skipped.
    // Events convolved via CalculateMaxLatencyDistribution:
    // - Event 1 (stall_time = 3.5ms, prob = 1.0)
    // - Event 2 (stall_time = 3.0ms, prob = 1.0)
    // Resulting maximum stall latency distribution is:
    // - 3.5 ms: prob = 1.0
    // - 3.0 ms: prob = (1 - 1.0) * 1.0 = 0.0
    // - 0.0 ms: prob = (1 - 1.0) * (1 - 1.0) = 0.0
    EXPECT_NEAR(dist.GetAverage(), 3.5, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 3);
    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 3.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].value, 3.5, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].prob, 1.0, 1e-9);
}

} // namespace performance

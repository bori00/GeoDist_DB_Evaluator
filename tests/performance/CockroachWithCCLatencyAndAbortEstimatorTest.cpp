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

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, LockToAcquire::WRITE, txn_rw);

    // With since_txn_start_ms = 8.0:
    // - real_min_start_time = 8 - 12 - 6 = -10 ms.
    // - real_max_start_time = 8 - 12 = -4 ms.
    // - For clock_error = -10.0:
    //   with_error_min = -20, with_error_max = -14
    //   fraction = 1.0
    //   stall_time = 3.0 ms
    //   stall_prob = 1.0 (since stalling count = 6 * 0.25 = 1.5)
    // - For clock_error = 0.0:
    //   with_error_min = -10, with_error_max = -4
    //   fraction = 1.0
    //   stall_time = 3.0 ms
    //   stall_prob = 1.0 (since stalling count = 6 * 0.5 = 3.0)
    // - For clock_error = 20.0:
    //   with_error_min = 10, with_error_max = 16 >= 0 -> skipped.
    // Convolved events:
    // - Event 1 (3.0 ms, prob = 1.0)
    // Resulting maximum stall latency distribution is:
    // - 3.0 ms: prob = 1.0
    // - 0.0 ms: prob = 0.0
    EXPECT_NEAR(dist.GetAverage(), 3.0, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 2);
    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 3.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetStallTimeDistributionForWaitingForWriteIntentTest_WithContentionExactValuePartiallyTriggered) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {5.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, LockToAcquire::WRITE, txn_rw);

    // With since_txn_start_ms = 8.0:
    // - real_min_start_time = 8 - 12 - 6 = -10 ms.
    // - real_max_start_time = 8 - 12 = -4 ms.
    // - For clock_error = -10.0:
    //   with_error_min = -20, with_error_max = -14
    //   fraction = 1.0
    //   stall_time = 3.0 ms
    //   stall_prob = 1.0 (since stalling count = 6 * 0.25 = 1.5)
    // - For clock_error = 5.0:
    //   with_error_min = -5, with_error_max = 1
    //   fraction = 5 / 6
    //   stall_time = (1 - 5/6 + 5/12) * 6 = 3.5 ms
    //   stall_prob = 1.0 (since stalling count = 6 * 0.5 * (5/6) = 2.5)
    // - For clock_error = 20.0:
    //   with_error_min = 10, with_error_max = 16 >= 0 -> skipped.
    // Convolved events:
    // - Event 1 (3.0 ms, prob = 1.0)
    // - Event 2 (3.5 ms, prob = 1.0)
    // Resulting maximum stall latency distribution is:
    // - 3.5 ms: prob = 1.0
    // - 3.0 ms: prob = 0.0
    // - 0.0 ms: prob = 0.0
    EXPECT_NEAR(dist.GetAverage(), 3.5, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 3);
    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 3.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].value, 3.5, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_NoContention) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    // Large database size means collision probability is basically 0.0
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(100000000, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, LockToAcquire::WRITE, txn_rw));
    EXPECT_NEAR(dist.GetAverage(), 0.0, 1e-4);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_WithContentionExactValue) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, LockToAcquire::WRITE, txn_rw));

    // With since_txn_start_ms = 8.0:
    // - time_to_write_intent = 12.0 ms, write_intent_stage_length = 6.0 ms.
    // - For txn_rw, read_key_count = 0, write_key_count = 1.
    //   So prob_rw = 0.0 (RW conflict probability is 0), and prob_ww = 1.0 (WW conflict probability is 1.0).
    //   This means only WW events trigger a refresh.
    // - For clock_error = -10.0, 0.0:
    //   max_start_time_ww = 8 - 12 - 6 = -10.0.
    //   Since min_start_time = -clock_error >= -10.0, max_start_time_ww <= min_start_time, so these are skipped.
    // - For clock_error = 20.0:
    //   min_start_time = -20, max_start_time = -10
    //   duration = 10.0 ms
    //   average_push = (-20.0 + -10.0) / 2.0 + 20.0 = 5.0 ms
    //   refresh_prob = 1.0
    // Events convolved via CalculateLatencyDistributionFromSetOfExclusiveEvents:
    // - Event 1 (5.0 ms, prob = 1.0)
    // Resulting maximum push latency distribution is:
    // - 5.0 ms: prob = 1.0
    // - All other values: prob = 0.0
    EXPECT_NEAR(dist.GetAverage(), 5.0, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 2);
    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 5.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_DifferentSinceStartTimeMs) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };

    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);

    // The point here is not the exact values by which the read timestamp would get updated, but rather that if since_txn_start_ms is higher,
    // than the change of a larger read refresh being requested is also higher.

    auto dist1 = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, LockToAcquire::WRITE, txn_rw));
    EXPECT_NEAR(dist1.GetAverage(), 0.1240, 1e-4);

    auto dist2 = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(100.0, LockToAcquire::WRITE, txn_rw));
    EXPECT_NEAR(dist2.GetAverage(), 25.2995, 1e-4);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_ReadLockAcquireExactValue) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_real(geo_local_srr, access_pattern_rw, "RW-Local-Real");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_real, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(600.0, LockToAcquire::READ, txn_rw_real));

    // With since_txn_start_ms = 600.0:
    // - time_to_write_intent = 12.0 ms.
    // - real_max_start_time_ms = 600.0 - 12.0 = 588.0 ms.
    // - kUncertaintyWindowMs = 500.0 ms.
    // - For all clock errors, min_start_time = -clock_error, and max_start_time is capped at 500.0 - clock_error.
    // - This means max_start_time - min_start_time = 500.0 ms (constant duration).
    // - Expected average push = (min_start_time + max_start_time) / 2 + clock_error = 250.0 ms.
    // - Since conflict_prob = 1.0, each event has probability 1.0.
    // - Convolving them all yields exactly 250.0 ms with probability 1.0.
    EXPECT_NEAR(dist.GetAverage(), 250.0, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 2);
    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 250.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshFailingTest_NoContention) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(100000000, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    double fail_prob = cc_estimator.GetProbOfReadRefreshFailing(600.0, 20.0, txn_rw);
    EXPECT_NEAR(fail_prob, 0.0, 1e-4);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshFailingTest_WithContentionExactValue) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_real(geo_local_srr, access_pattern_rw, "RW-Local-Real");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_real, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);
    
    double fail_prob = cc_estimator.GetProbOfReadRefreshFailing(600.0, 20.0, txn_rw_real);
    EXPECT_NEAR(fail_prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshFailingTest_WithContention_DifferentSinceStartTime) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_real(geo_local_srr, access_pattern_rw, "RW-Local-Real");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_real, 1.0} };

    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);

    double fail_prob1 = cc_estimator.GetProbOfReadRefreshFailing(10.0, 20.0, txn_rw_real);
    EXPECT_NEAR(fail_prob1, 0.0297, 1e-5);

    // I didn't manually calculate the fail probs here. My point is to verify that if since_start_time_ms is higher, then
    // the chance of a read refresh failure is also higher.
    double fail_prob2 = cc_estimator.GetProbOfReadRefreshFailing(100.0, 20.0, txn_rw_real);
    EXPECT_NEAR(fail_prob2, 0.18209, 1e-5);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetReadRefreshTimeTest) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    
    // 1. Local transaction (SR write distribution and Home locality)
    TxnGeoCategory geo_local(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_local(geo_local, access_pattern_rw, "LocalTxn");
    
    // 2. Not Local transaction (MR write distribution)
    TxnGeoCategory geo_remote(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_remote(geo_remote, access_pattern_remote_rw, "RemoteTxn");

    std::vector<TxnTypeAndData> txn_types = { {txn_local, 0.5}, {txn_remote, 0.5} };
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(100000000, 1);
    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);

    EXPECT_DOUBLE_EQ(cc_estimator.GetReadRefreshTime(txn_local), environment::kInRegionTxnReadTimeMs);
    EXPECT_DOUBLE_EQ(cc_estimator.GetReadRefreshTime(txn_remote), environment::kWRTTMs);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerBeyondGivenTimestampTest) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_real(geo_local_srr, access_pattern_rw, "RW-Local-Real");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_real, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    std::vector<ValueAndProb<double>> test_error_patterns = {
        {-10.0, 0.25},
        {0.0, 0.5},
        {20.0, 0.25}
    };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, test_error_patterns);

    double prob_above_200 = cc_estimator.GetProbOfReadRefreshTriggerBeyondGivenTimestamp(600.0, LockToAcquire::READ, txn_rw_real, 200.0);
    EXPECT_NEAR(prob_above_200, 1.0, 1e-9);

    double prob_above_300 = cc_estimator.GetProbOfReadRefreshTriggerBeyondGivenTimestamp(600.0, LockToAcquire::READ, txn_rw_real, 300.0);
    EXPECT_NEAR(prob_above_300, 0.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ComputeAdditionalSuccessLatenciesSimpleContentionTest) {
    // Walkthrough / Intermediary calculation comments:
    // We create a local transaction (SR, Home) with 10 TPS and database size 1.
    // 1. Transaction Type phase latencies:
    //    - no_contention_phase_1 = 6.0 ms
    //    - read_timestamp_marked = 6.0 ms
    //    - write_intent_stored = 6.0 ms
    //    - no_contention_phase_2 = 0.0 ms
    //    - read_refresh_time = 6.0 ms
    // 2. Read Refresh Trigger in Read Phase:
    //    - GetProbOfReadRefreshTrigger(6.0, LockToAcquire::READ, txn_rw)
    //      - since_txn_start_ms = 6.0, time_to_write_intent = 12.0
    //      - max_start_time_ms = 6.0 - 12.0 = -6.0 -> no refresh triggered (push = 0.0 with prob 1.0)
    //    - read_stall_time: GetStallTimeDistributionForWaitingForWriteIntent(6.0, LockToAcquire::READ, txn_rw)
    //      - since_txn_start_ms = 6.0, time_to_write_intent = 12.0, stage_length = 6.0
    //      - real_min_start_time_ms = -12.0, real_max_start_time_ms = -6.0
    //      - fraction = 1.0, txns_count = 10 TPS * 6.0 ms = 0.06 txns
    //      - stall_time = 0.5 * 6.0 = 3.0 ms, stall_prob = 1.0 - 0.0^0.06 = 1.0 (constant 3.0 ms)
    // 3. Read Refresh Trigger in Write Phase:
    //    - timestamp_at_write_attempt = 6.0 (read attempt) + 6.0 (read mark) + 3.0 (read stall) = 15.0 ms
    //    - GetProbOfReadRefreshTrigger(15.0, LockToAcquire::WRITE, txn_rw)
    //      - since_txn_start_ms = 15.0
    //      - RW conflict: real_max_start_time_rw = 15.0 - 6.0 = 9.0 ms
    //        - min_start_time_ms = 0.0, max_start_time_ms = 9.0 (duration = 9.0 ms)
    //        - txns_count = 10 TPS * 9.0 ms = 0.09 txns
    //        - average_push_ms = (0.0 + 9.0) / 2.0 = 4.5 ms
    //        - refresh_prob = 1.0 - 0.0^0.09 = 1.0 (constant 4.5 ms push)
    //      - WW conflict: real_max_start_time_ww = 15.0 - 12.0 (time_to_write_intent) - 6.0 (stored) = -3.0 ms
    //        - min_start_time_ms = 0.0, max_start_time_ms = -3.0
    //        - Since max_start_time_ms <= min_start_time_ms, WW conflict duration is 0.0 ms, yielding 0.0 probability.
    //    - write_stall_time: GetStallTimeDistributionForWaitingForWriteIntent(15.0 - 4.5 = 10.5, LockToAcquire::WRITE, txn_rw)
    //      - since_txn_start_ms = 10.5
    //      - real_min_start_time_ms = -7.5, real_max_start_time_ms = -1.5
    //      - fraction = 1.0, stall_time = 0.5 * 6.0 = 3.0 ms, stall_prob = 1.0
    // 4. Success Latency:
    //    - total_stall_time = convolve(3.0, 3.0) = 6.0 ms
    //    - total_read_refresh_time = 1 * 6.0 = 6.0 ms
    //    - shifted_total_stall_time = 6.0 + 6.0 = 12.0 ms
    //    - prob_scenario_and_success = 1.0 (read success) * 1.0 (write push) * 1.0 (no abort) = 1.0
    //    - Expected additional success latency is exactly 12.0 ms.

    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    auto workload = std::make_shared<Workload>(10.0, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);
    std::vector<ValueAndProb<double>> error_patterns = { {0.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Assert that GetPhaseLatencies returns exactly what we expect:
    auto phase_latencies = cc_estimator.GetPhaseLatencies(txn_rw);
    EXPECT_DOUBLE_EQ(phase_latencies.no_contention_phase_1, 6.0);
    EXPECT_DOUBLE_EQ(phase_latencies.read_timestamp_marked, 6.0);
    EXPECT_DOUBLE_EQ(phase_latencies.write_intent_stored, 6.0);
    EXPECT_DOUBLE_EQ(phase_latencies.no_contention_phase_2, 0.0);

    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    const auto& additional_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(additional_latencies.size(), 1);
    ASSERT_NE(additional_latencies[0], nullptr);

    EXPECT_DOUBLE_EQ(additional_latencies[0]->GetAverage(), 12.0);
    const auto& dist_ref = additional_latencies[0]->GetDistribution();
    bool found_12 = false;
    for (const auto& vp : dist_ref) {
        if (std::abs(vp.value - 12.0) < 1e-9) {
            EXPECT_NEAR(vp.prob, 1.0, 1e-9);
            found_12 = true;
        } else {
            EXPECT_NEAR(vp.prob, 0.0, 1e-9);
        }
    }
    EXPECT_TRUE(found_12);
}

} // namespace performance

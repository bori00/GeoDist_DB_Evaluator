#include <gtest/gtest.h>
#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>
#include <vector>
#include <iomanip>

namespace performance {

class CockroachWithCCLatencyAndAbortEstimatorTestPeer {
public:
    static const std::vector<std::shared_ptr<DistributionOfLatency>>& GetReadRefreshAbortLatencies(const CockroachWithCCLatencyAndAbortEstimator& estimator) {
        return estimator.read_refresh_abort_latencies;
    }
    static const std::vector<std::shared_ptr<AbortRate>>& GetReadRefreshAbortRates(const CockroachWithCCLatencyAndAbortEstimator& estimator) {
        return estimator.read_refresh_abort_rates;
    }
    static const std::vector<std::shared_ptr<AbortRate>>& GetDeadlockAbortRates(const CockroachWithCCLatencyAndAbortEstimator& estimator) {
        return estimator.deadlock_abort_rates;
    }
    static const std::vector<std::shared_ptr<DistributionOfLatency>>& GetDeadlockAbortLatencies(const CockroachWithCCLatencyAndAbortEstimator& estimator) {
        return estimator.deadlock_abort_latencies;
    }
};

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, TakeOverNetworkingValues) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);

    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro1(geo_local_srr, access_pattern_ro, "RO-Local-1");
    TxnType txn_ro2(geo_local_srr, access_pattern_ro, "RO-Local-2");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro1, 0.5},
        {txn_ro2, 0.5}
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
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(150.0, OperationToExecute::READ, txn_ro);
    
    EXPECT_DOUBLE_EQ(dist.GetAverage(), 0.0);
    ASSERT_EQ(dist.GetDistribution().size(), 1);
    EXPECT_DOUBLE_EQ(dist.GetDistribution()[0].value, 0.0);
    EXPECT_DOUBLE_EQ(dist.GetDistribution()[0].prob, 1.0);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetStallTimeDistributionForWaitingForWriteIntentTest_WithContention) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    // 1000 txns/second to ensure some concurrent transaction count
    auto workload = std::make_shared<Workload>(1000, txn_types);
    // Tiny database size (size 1) to ensure high conflict probability
    auto db_size = std::make_shared<GlobalDBSize>(1, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, OperationToExecute::WRITE, txn_rw);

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
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, OperationToExecute::WRITE, txn_rw);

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
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    
    auto dist = cc_estimator.GetStallTimeDistributionForWaitingForWriteIntent(8.0, OperationToExecute::WRITE, txn_rw);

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
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    // Large database size means collision probability is basically 0.0
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(100000000, 1);

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::WRITE, txn_rw));
    EXPECT_NEAR(dist.GetAverage(), 0.0, 1e-4);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_WithContentionExactValue) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::WRITE, txn_rw));

    // With since_txn_start_ms = 8.0:
    // - time_to_write_intent = 12.0 ms, write_intent_stage_length = 6.0 ms, no_contention_phase_1 = 0.0 ms.
    // - For txn_rw, read_key_count = 1, write_key_count = 1 (prob_rw = 1.0, prob_ww = 1.0).
    // - Event generation across HLC clock_error scenarios:
    //   1. clock_error = -10.0 ms (prob = 0.25): min_start_time = 10.0 ms.
    //      Max start times (8.0 ms for RW, -10.0 ms for WW) are <= min_start_time -> 0 events added.
    //   2. clock_error = 0.0 ms (prob = 0.5): min_start_time = 0.0 ms.
    //      RW conflict: max_start_time_rw = 8.0 ms, txns_count = 1000 * 0.5 * 0.008 = 4.0.
    //      average_push = (0.0 + 8.0)/2 + 0.0 = 4.0 ms (refresh_prob = 1.0). -> Event (4.0 ms, 1.0)
    //      WW conflict: max_start_time_ww = -10.0 ms <= 0.0 -> skipped.
    //   3. clock_error = 20.0 ms (prob = 0.25): min_start_time = -20.0 ms.
    //      RW conflict: max_start_time_rw = 8.0 ms, txns_count = 1000 * 0.25 * 0.028 = 7.0.
    //      average_push = (-20.0 + 8.0)/2 + 20.0 = 14.0 ms (refresh_prob = 1.0). -> Event (14.0 ms, 1.0)
    //      WW conflict: max_start_time_ww = -10.0 ms, txns_count = 1000 * 0.25 * 0.010 = 2.5.
    //      average_push = (-20.0 + -10.0)/2 + 20.0 = 5.0 ms (refresh_prob = 1.0). -> Event (5.0 ms, 1.0)
    //
    // Convolution via CalculateLatencyDistributionFromSetOfExclusiveEvents:
    // - Events grouped in descending order of latency: 14.0 ms, 5.0 ms, 4.0 ms.
    // - Highest latency (14.0 ms) has refresh_prob = 1.0.
    //   P(max_latency == 14.0 ms) = cumulative_no_higher (1.0) * prob_at_least_one (1.0) = 1.0.
    //   Cumulative probability of no higher conflict becomes (1.0 * (1.0 - 1.0)) = 0.0.
    // - Lower latencies (5.0 ms, 4.0 ms, 0.0 ms) multiply by remaining cumulative prob (0.0) -> prob = 0.0.
    //
    // DistributionOfLatency sorts buckets by value in ascending order:
    // Bucket 0: 0.0 ms (prob = 0.0)
    // Bucket 1: 4.0 ms (prob = 0.0)
    // Bucket 2: 5.0 ms (prob = 0.0)
    // Bucket 3: 14.0 ms (prob = 1.0)
    EXPECT_NEAR(dist.GetAverage(), 14.0, 1e-9);
    
    ASSERT_EQ(dist.GetDistribution().size(), 4);

    EXPECT_NEAR(dist.GetDistribution()[0].value, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[0].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].value, 4.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[1].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].value, 5.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[2].prob, 0.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[3].value, 14.0, 1e-9);
    EXPECT_NEAR(dist.GetDistribution()[3].prob, 1.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetProbOfReadRefreshTriggerTest_DifferentSinceStartTimeMs) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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

    auto dist1 = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(8.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::WRITE, txn_rw));
    EXPECT_NEAR(dist1.GetAverage(), 1.2100, 1e-4);

    auto dist2 = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(100.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::WRITE, txn_rw));
    EXPECT_NEAR(dist2.GetAverage(), 43.5222, 1e-4);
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
    
    auto dist = DistributionOfLatency(cc_estimator.GetProbOfReadRefreshTrigger(600.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::READ, txn_rw_real));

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

    // 3. Mixed transaction (SR read distribution, MR write distribution, Home locality)
    TxnGeoCategory geo_mixed(TxnDataDistribution(TxnDataDistribution::SR, TxnDataDistribution::MR), TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_mixed(geo_mixed, access_pattern_remote_rw, "MixedTxn");

    std::vector<TxnTypeAndData> txn_types = { {txn_local, 0.33}, {txn_remote, 0.33}, {txn_mixed, 0.34} };
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(100000000, 1);
    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);

    EXPECT_TRUE(cc_estimator.IsLocal(txn_local));
    EXPECT_FALSE(cc_estimator.IsLocal(txn_remote));
    EXPECT_FALSE(cc_estimator.IsLocal(txn_mixed));

    EXPECT_TRUE(cc_estimator.IsReadLocal(txn_local));
    EXPECT_TRUE(cc_estimator.IsWriteLocal(txn_local));

    EXPECT_FALSE(cc_estimator.IsReadLocal(txn_remote));
    EXPECT_FALSE(cc_estimator.IsWriteLocal(txn_remote));

    EXPECT_TRUE(cc_estimator.IsReadLocal(txn_mixed));
    EXPECT_FALSE(cc_estimator.IsWriteLocal(txn_mixed));

    EXPECT_DOUBLE_EQ(cc_estimator.GetReadRefreshTime(txn_local), environment::kInRegionTxnReadTimeMs);
    EXPECT_DOUBLE_EQ(cc_estimator.GetReadRefreshTime(txn_remote), environment::kWRTTMs);
    EXPECT_DOUBLE_EQ(cc_estimator.GetReadRefreshTime(txn_mixed), environment::kInRegionTxnReadTimeMs);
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

    double prob_above_200 = cc_estimator.GetProbOfReadRefreshTriggerBeyondGivenTimestamp(600.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::READ, txn_rw_real, 200.0);
    EXPECT_NEAR(prob_above_200, 1.0, 1e-9);

    double prob_above_300 = cc_estimator.GetProbOfReadRefreshTriggerBeyondGivenTimestamp(600.0, cockroach_config::kUncertaintyWindowMs, OperationToExecute::READ, txn_rw_real, 300.0);
    EXPECT_NEAR(prob_above_300, 0.0, 1e-9);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ComputeAdditionalSuccessLatenciesSimpleContentionTest) {
    // Walkthrough / Intermediary calculation comments:
    // We create a local transaction (SR, Home) with 10 TPS and database size 1.
    // Since transaction count is N < 1.0, the conflict probability uses the
    // piece-wise first order linear approximation:
    // GetConflictProbabilityForNTransactions(p, N) = N * p.
    //
    // 1. Transaction Type phase latencies:
    //    - no_contention_phase_1 = 0.0 ms
    //    - read_timestamp_marked = 12.0 ms
    //    - write_intent_stored = 6.0 ms
    //    - no_contention_phase_2 = 0.0 ms
    //    - read_refresh_time = 6.0 ms
    //
    // 2. Read Refresh in Read Phase:
    //    - Evaluated at since_txn_start_ms = 0.0 (at read attempt).
    //    - Blocker must have reached the write intent stage:
    //      real_max_start_time_ms = 0.0 - 12.0 = -12.0 ms.
    //    - Since clock error = 0.0, overlap range must lie above min_start_time_ms = -0.0 = 0.0 ms.
    //    - Overlap range is [0.0, -12.0] ms. Since max <= min, overlap duration is 0,
    //      meaning read refresh probability in read phase is exactly 0.0 (no push).
    //
    // 3. Read Phase Stall:
    //    - GetStallTimeDistributionForWaitingForWriteIntent(0.0, OperationToExecute::READ, txn_rw)
    //      - since_txn_start_ms = 0.0, time_to_write_intent = 12.0, stage_length = 6.0
    //      - real_min_start_time_ms = -18.0, real_max_start_time_ms = -12.0
    //      - fraction = 1.0, txns_count = 10 TPS * 6.0 ms = 0.06 txns
    //      - stall_time = 0.5 * 6.0 = 3.0 ms
    //      - stall_prob = GetConflictProbabilityForNTransactions(1.0, 0.06) = 0.06
    //      - read_stall_time is 3.0 ms with prob 0.06, 0.0 ms with prob 0.94.
    //
    // 4. Write Phase Events:
    //    - To reduce computational complexity, the model advances the write attempt timestamp by the
    //      average read stall time:
    //      timestamp_at_write_attempt = no_contention_phase_1 + read_timestamp_marked + read_stall_time.GetAverage()
    //                                 = 0.0 ms + 12.0 ms + (3.0 ms * 0.06 + 0.0 ms * 0.94) = 12.18 ms.
    //    - RW Conflict (Read Refresh Trigger) check at 12.18 ms:
    //      - duration = 12.18 - 6.0 = 6.18 ms (for blocker j=txn_rw).
    //      - txns_count = 10 TPS * 6.18 ms = 0.0618.
    //      - refresh_prob = GetConflictProbabilityForNTransactions(1.0, 0.0618) = 0.0618.
    //      - average_push = (0.0 + 6.18) / 2.0 = 3.09 ms.
    //      - This yields two write refresh paths:
    //        * Path 1 (Refresh triggered, push = 3.09 ms, prob = 0.0618).
    //        * Path 2 (No refresh, push = 0.0 ms, prob = 0.9382).
    //
    // 5. Write Stall calculations for each path:
    //    - Under Path 1 (push = 3.09 ms):
    //      - since_txn_start_ms = 12.18 - 3.09 = 9.09 ms.
    //      - blocker range limits are both < 0, fraction = 1.0.
    //      - stall_prob = GetConflictProbabilityForNTransactions(1.0, 0.06) = 0.06.
    //      - stall_time = 3.0 ms.
    //    - Under Path 2 (push = 0.0 ms):
    //      - since_txn_start_ms = 12.18 ms.
    //      - blocker range: [-5.82, 0.18] ms.
    //      - fraction = 5.82 / 6.0 = 0.97.
    //      - stall_prob = GetConflictProbabilityForNTransactions(1.0, 0.06 * 0.97) = 0.0582.
    //      - stall_time = (1 - 0.97 + 0.97/2) * 6.0 = 3.09 ms.
    //
    // 6. Convolution / Unification Formulas:
    //    We combine read stall (3.0 ms with prob 0.06, 0.0 ms with prob 0.94) and the write phase paths:
    //    - Under Path 2 (No write refresh, push = 0.0 ms, prob = 0.9382):
    //      * Latency 0.0 ms: read_stall = 0.0, write_stall = 0.0
    //        prob = 0.9382 * 0.94 * 0.880581 = 0.7774634344
    //      * Latency 3.0 ms: read_stall = 3.0, write_stall = 0.0
    //        prob = 0.9382 * 0.06 * 0.880581 = 0.0496253256
    //      * Latency 3.09 ms: read_stall = 0.0, write_stall = 3.09
    //        prob = 0.9382 * 0.94 * 0.0582 = 0.0480445656
    //      * Latency 6.09 ms: read_stall = 3.0, write_stall = 3.09
    //        prob = 0.9382 * 0.06 * 0.0582 = 0.0030666744
    //    - Under Path 1 (Write refresh, push = 3.09 ms, prob = 0.0618):
    //      (Note: Latency is shifted by 6.0 ms read refresh overhead)
    //      * Latency 6.0 ms: read_stall = 0.0, write_stall = 0.0
    //        prob = 0.0618 * 0.94 * (1 - 0.06) * S = 0.10762248
    //      * Latency 9.0 ms: (read_stall = 3.0, write_stall = 0.0) or (read_stall = 0.0, write_stall = 3.0)
    //        prob = 0.0618 * (0.06 * (1 - 0.06) + 0.94 * 0.06) * S = 0.01373904
    //      * Latency 12.0 ms: read_stall = 3.0, write_stall = 3.0
    //        prob = 0.0618 * 0.06 * 0.06 * S = 0.00043848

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
    EXPECT_DOUBLE_EQ(phase_latencies.no_contention_phase_1, 0.0);
    EXPECT_DOUBLE_EQ(phase_latencies.read_timestamp_marked, 12.0);
    EXPECT_DOUBLE_EQ(phase_latencies.write_intent_stored, 6.0);
    EXPECT_DOUBLE_EQ(phase_latencies.no_contention_phase_2, 0.0);

    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    const auto& additional_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(additional_latencies.size(), 1);
    ASSERT_NE(additional_latencies[0], nullptr);

    EXPECT_NEAR(additional_latencies[0]->GetAverage(), 1.0906577316, 1e-9);
    const auto& dist_ref = additional_latencies[0]->GetDistribution();
    ASSERT_EQ(dist_ref.size(), 7);
    
    EXPECT_DOUBLE_EQ(dist_ref[0].value, 0.0);
    EXPECT_NEAR(dist_ref[0].prob, 0.7774634344, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[1].value, 3.0);
    EXPECT_NEAR(dist_ref[1].prob, 0.0496253256, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[2].value, 3.09);
    EXPECT_NEAR(dist_ref[2].prob, 0.0480445656, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[3].value, 6.0);
    EXPECT_NEAR(dist_ref[3].prob, 0.10762248, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[4].value, 6.09);
    EXPECT_NEAR(dist_ref[4].prob, 0.0030666744, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[5].value, 9.0);
    EXPECT_NEAR(dist_ref[5].prob, 0.01373904, 1e-9);

    EXPECT_DOUBLE_EQ(dist_ref[6].value, 12.0);
    EXPECT_NEAR(dist_ref[6].prob, 0.00043848, 1e-9);
}

/**
 * @brief Test for computing additional success latencies under contention for a Remote transaction (10 TPS).
 * 
 * What is tested here:
 * 1. Transaction Locality: The transaction is remote (MR write distribution, Home locality), so IsLocal returns false.
 * 2. Delay Scaling with Network RTT: For remote transactions, the read refresh overhead is kWRTTMs (200 ms) 
 *    instead of the in-region read time (6 ms). Consequently, any triggered read refresh will push the write attempt 
 *    timestamp by 200 ms.
 * 3. Additional Latency under Remote Workloads: Any failures or stalls are penalized by cross-region round-trip delay. 
 *    This highlights that additional success latencies under contention are dramatically higher (by orders of magnitude) 
 *    for workloads dominated by remote transactions compared to local workloads under identical contention conditions.
 */
TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ComputeAdditionalSuccessLatenciesSimpleContentionTest_Remote) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    
    // MR write distribution and Home locality => Non-local (IsLocal returns false)
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_remote(geo_remote_srr, access_pattern_remote_rw, "RW-Remote");
    
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_remote, 1.0} };
    auto workload = std::make_shared<Workload>(10.0, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 10000000);
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Verify it is Remote (non-local):
    EXPECT_FALSE(cc_estimator.IsLocal(txn_rw_remote));

    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    const auto& additional_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(additional_latencies.size(), 1);
    ASSERT_NE(additional_latencies[0], nullptr);

    // Note: The expected probabilities below are slightly different compared to the original
    // linear approximation because we corrected latency_utils::GetNoConflictProbabilityForNTransactions
    // to use the multiplicative power-based formula std::pow(1.0 - p, N) for N < 1. This resolves
    // probability consistency issues in Spanner/Estimator models, shifting the convolved probabilities
    // in this test by a very small fraction (order of 10^-15).
    EXPECT_NEAR(additional_latencies[0]->GetAverage(), 3.21091240464e-04, 1e-12);
    const auto& dist_ref = additional_latencies[0]->GetDistribution();
    ASSERT_EQ(dist_ref.size(), 7);

    EXPECT_DOUBLE_EQ(dist_ref[0].value, 0.0);
    EXPECT_NEAR(dist_ref[0].prob, 9.99998376004e-01, 1e-10);

    EXPECT_DOUBLE_EQ(dist_ref[1].value, 97.0);
    EXPECT_NEAR(dist_ref[1].prob, 3.59999439234e-08, 1e-18);

    EXPECT_DOUBLE_EQ(dist_ref[2].value, 200.0);
    EXPECT_NEAR(dist_ref[2].prob, 1.58799526277e-06, 1e-15);

    EXPECT_NEAR(dist_ref[3].value, 275.0, 1e-5);
    EXPECT_NEAR(dist_ref[3].prob, 1.26975664214e-13, 1e-22);

    EXPECT_DOUBLE_EQ(dist_ref[4].value, 297.0);
    EXPECT_NEAR(dist_ref[4].prob, 5.08318501808e-14, 1e-23);

    EXPECT_NEAR(dist_ref[5].value, 372.0, 1e-5);
    EXPECT_NEAR(dist_ref[5].prob, 4.57112421483e-21, 1e-30);

    EXPECT_DOUBLE_EQ(dist_ref[6].value, 400.0);
    EXPECT_NEAR(dist_ref[6].prob, 3.58334443503e-13, 1e-22);
}

/**
 * @brief Test for computing additional success latencies under contention for a Remote transaction with higher rate (100 TPS).
 * 
 * What is tested here:
 * 1. Scaling of Contention: Using the same transaction data as the 10 TPS test, this test runs at 100 TPS.
 * 2. Predictable Estimator Scaling: At low transaction counts, conflict and stall probabilities scale linearly. 
 *    The average additional success latency increases exactly tenfold (~0.0032 ms vs ~0.00032 ms).
 * 3. Compounded Delays: Under workloads dominated by remote transactions, high transaction rates multiply the 
 *    frequency of expensive cross-region read refreshes (200 ms delay each) and write stalls, showing that 
 *    contention is much more punishing in geo-distributed systems.
 */
TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ComputeAdditionalSuccessLatenciesSimpleContentionTest_Remote_2) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);

    // MR write distribution and Home locality => Non-local (IsLocal returns false)
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_remote(geo_remote_srr, access_pattern_remote_rw, "RW-Remote");

    std::vector<TxnTypeAndData> txn_types = { {txn_rw_remote, 1.0} };
    auto workload = std::make_shared<Workload>(100.0, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 10000000);
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Verify it is Remote (non-local):
    EXPECT_FALSE(cc_estimator.IsLocal(txn_rw_remote));

    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    const auto& additional_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(additional_latencies.size(), 1);
    ASSERT_NE(additional_latencies[0], nullptr);

    // Note: The expected probabilities below are slightly different compared to the original
    // linear approximation because we corrected latency_utils::GetNoConflictProbabilityForNTransactions
    // to use the multiplicative power-based formula std::pow(1.0 - p, N) for N < 1. This resolves
    // probability consistency issues in Spanner/Estimator models, shifting the convolved probabilities
    // in this test by a very small fraction (order of 10^-15).
    EXPECT_NEAR(additional_latencies[0]->GetAverage(), 3.21084261677e-03, 1e-12);
    const auto& dist_ref = additional_latencies[0]->GetDistribution();
    ASSERT_EQ(dist_ref.size(), 7);

    EXPECT_DOUBLE_EQ(dist_ref[0].value, 0.0);
    EXPECT_NEAR(dist_ref[0].prob, 0.999983760433, 1e-10);

    EXPECT_DOUBLE_EQ(dist_ref[1].value, 97.0);
    EXPECT_NEAR(dist_ref[1].prob, 3.59994236425e-07, 1e-15);

    EXPECT_DOUBLE_EQ(dist_ref[2].value, 200.0);
    EXPECT_NEAR(dist_ref[2].prob, 1.58795192081e-05, 1e-12);

    EXPECT_NEAR(dist_ref[3].value, 275.0, 1e-5);
    EXPECT_NEAR(dist_ref[3].prob, 1.26972529278e-11, 1e-18);

    EXPECT_DOUBLE_EQ(dist_ref[4].value, 297.0);
    EXPECT_NEAR(dist_ref[4].prob, 5.08304571514e-12, 1e-19);

    EXPECT_NEAR(dist_ref[5].value, 372.0, 1e-5);
    EXPECT_NEAR(dist_ref[5].prob, 4.57101210367e-18, 1e-25);

    EXPECT_DOUBLE_EQ(dist_ref[6].value, 400.0);
    EXPECT_NEAR(dist_ref[6].prob, 3.58320115592e-11, 1e-18);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ComputeAdditionalSuccessLatenciesSimpleContentionTest_AbortCalculation) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);

    // MR write distribution and Home locality => Non-local (IsLocal returns false)
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_remote(geo_remote_srr, access_pattern_remote_rw, "RW-Remote");

    std::vector<TxnTypeAndData> txn_types = { {txn_rw_remote, 1.0} };
    auto workload = std::make_shared<Workload>(10.0, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 10000000);
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Run the computation
    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

    // Verify abort rate
    auto abort_rates = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetReadRefreshAbortRates(cc_estimator);
    ASSERT_EQ(abort_rates.size(), 1);
    ASSERT_NE(abort_rates[0], nullptr);
    
    double abort_rate = abort_rates[0]->GetConstantRate();
    // Verify it aborts with a small but non-zero probability due to read refresh failures.
    // Note: The expected abort rate is slightly different compared to the original linear
    // approximation because we corrected latency_utils::GetNoConflictProbabilityForNTransactions
    // to use the multiplicative power-based formula std::pow(1.0 - p, N) for N < 1. This resolves
    // probability consistency issues in Spanner/Estimator models, shifting the abort rate
    // in this test by a very small fraction (order of 10^-21).
    EXPECT_GT(abort_rate, 0.0);
    EXPECT_LT(abort_rate, 1.0);
    EXPECT_NEAR(abort_rate, 3.032851549581e-12, 1e-24);

    // Verify abort latency distribution
    auto abort_latencies = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetReadRefreshAbortLatencies(cc_estimator);
    ASSERT_EQ(abort_latencies.size(), 1);
    ASSERT_NE(abort_latencies[0], nullptr);

    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    EXPECT_FALSE(abort_dist.empty());

    // Verify that the probabilities in the abort latency distribution are normalized and sum to 1.0
    double total_prob = 0.0;
    for (const auto& vp : abort_dist) {
        total_prob += vp.prob;
        // Verify all abort latencies are reasonable and >= 0.0
        EXPECT_GE(vp.value, 0.0);
    }
    EXPECT_NEAR(total_prob, 1.0, 1e-9);
}

/**
 * @brief Test verifying that the read refresh abort rate increases monotonically with transaction rate.
 * 
 * Logic being tested:
 * - With a fixed database size (1,000 keys) and increasing transaction rate (1 TPS to 10,000 TPS):
 *   - The number of concurrent transactions increases, which directly raises the probability of concurrent 
 *     write intents (conflicts) on any accessed key.
 *   - Consequently, the probability of read refreshes failing (and causing transaction aborts) rises.
 *   - The test asserts that the abort rate starts close to 0.0 at low load (1 TPS) and scales monotonically 
 *     up to nearly 1.0 (99%+) under extreme contention (10,000 TPS).
 */
TEST(CockroachWithCCLatencyAndAbortEstimatorTest, AbortRateScalesWithTxnRate) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_remote(geo_remote_srr, access_pattern_remote_rw, "RW-Remote");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_remote, 1.0} };
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    // Use a moderate database size so conflict scaling is visible and smooth
    auto db_size = std::make_shared<GlobalDBSize>(2, 1000);

    // Test transaction rates (TPS) from 1 to 5000
    std::vector<double> tps_values = {1.0, 10.0, 100.0, 1000.0, 5000.0, 10000};
    double prev_abort_rate = -1.0;

    for (double tps : tps_values) {
        auto workload = std::make_shared<Workload>(tps, txn_types);
        CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);
        cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

        auto abort_rates = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetReadRefreshAbortRates(cc_estimator);
        double abort_rate = abort_rates[0]->GetConstantRate();

        if (tps == 1.0) {
            // Under 1 TPS with 1000 keys, the conflict/abort rate should be very close to 0
            EXPECT_NEAR(abort_rate, 0.0, 1e-4);
        }

        if (prev_abort_rate >= 0.0) {
            // As txn rate increases, abort rate must increase monotonically
            EXPECT_GT(abort_rate, prev_abort_rate);
        }
        prev_abort_rate = abort_rate;
    }
    // At the highest TPS, the abort rate should be very significant
    EXPECT_GT(prev_abort_rate, 0.99);
}

/**
 * @brief Test verifying that the read refresh abort rate increases monotonically as the database size decreases.
 * 
 * Logic being tested:
 * - With a fixed transaction rate (1,000 TPS) and a shrinking database size (10M keys down to 100 keys):
 *   - The key space density increases, meaning concurrent transactions are far more likely to target 
 *     overlapping keys.
 *   - The increased conflict probability drives up the probability of read refresh failures and write stalls.
 *   - The test asserts that the abort rate is negligible at 10M keys (close to 0.0) and grows monotonically 
 *     to nearly 1.0 (99%+) as the database size shrinks to 100 keys.
 */
TEST(CockroachWithCCLatencyAndAbortEstimatorTest, AbortRateScalesWithDBSize) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_remote(geo_remote_srr, access_pattern_remote_rw, "RW-Remote");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw_remote, 1.0} };
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    // Fixed transaction rate of 1000 TPS
    auto workload = std::make_shared<Workload>(1000.0, txn_types);

    // Test decreasing database size (number of keys)
    std::vector<long long> db_sizes = {10000000, 100000, 10000, 1000, 200, 100};
    double prev_abort_rate = -1.0;

    for (long long keys : db_sizes) {
        auto db_size = std::make_shared<GlobalDBSize>(2, keys);
        CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);
        cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();

        auto abort_rates = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetReadRefreshAbortRates(cc_estimator);
        double abort_rate = abort_rates[0]->GetConstantRate();

        if (keys == 10000000) {
            // For a massive database of 10M keys under 1000 TPS, abort rate should be very close to 0
            EXPECT_NEAR(abort_rate, 0.0, 1e-4);
        }

        if (prev_abort_rate >= 0.0) {
            // As DB size decreases, density of conflicts increases, so abort rate must increase monotonically
            EXPECT_GT(abort_rate, prev_abort_rate);
        }
        prev_abort_rate = abort_rate;
    }
    // For a tiny database of 100 keys under 1000 TPS, the abort rate should be very significant
    EXPECT_GT(prev_abort_rate, 0.99);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, GetExpectedWWConflictCyclesOfLengthTwoTest) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(10, 5);
    auto access_pattern_remote_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    auto access_pattern_local_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    
    // MR write distribution
    TxnGeoCategory geo_mr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_mr(geo_mr, access_pattern_remote_rw, "RW-MR");

    // SR write distribution
    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_sr(geo_sr, access_pattern_local_rw, "RW-SR");

    std::vector<TxnTypeAndData> txn_types = { 
        {txn_rw_mr, 0.5},
        {txn_rw_sr, 0.5}
    };
    auto workload = std::make_shared<Workload>(10.0, txn_types); // Total TPS = 10 => 5 TPS each
    auto db_size = std::make_shared<GlobalDBSize>(2, 1000);
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Manually evaluate the conflict probabilities
    ConflictProbability cp_0_0 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*txn_rw_mr.kTxnDataAccessPattern, *txn_rw_mr.kTxnDataAccessPattern, *db_size);
    ConflictProbability cp_0_1 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*txn_rw_mr.kTxnDataAccessPattern, *txn_rw_sr.kTxnDataAccessPattern, *db_size);
    ConflictProbability cp_1_0 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*txn_rw_sr.kTxnDataAccessPattern, *txn_rw_mr.kTxnDataAccessPattern, *db_size);
    ConflictProbability cp_1_1 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*txn_rw_sr.kTxnDataAccessPattern, *txn_rw_sr.kTxnDataAccessPattern, *db_size);

    double expected_cycles_mr = 0.1375 * cp_0_0.prob_ww + 0.0125 * cp_0_1.prob_ww;
    double expected_cycles_sr = 0.0125 * cp_1_0.prob_ww + 0.0125 * cp_1_1.prob_ww;

    EXPECT_DOUBLE_EQ(cc_estimator.GetExpectedWWConflictCyclesOfLengthTwo(0), expected_cycles_mr);
    EXPECT_DOUBLE_EQ(cc_estimator.GetExpectedWWConflictCyclesOfLengthTwo(1), expected_cycles_sr);

    // Verify deadlock abort probability calculation
    EXPECT_DOUBLE_EQ(cc_estimator.GetProbOfAbortDueToDeadlock(0), 1.0 - std::pow(0.5, expected_cycles_mr));
    EXPECT_DOUBLE_EQ(cc_estimator.GetProbOfAbortDueToDeadlock(1), 1.0 - std::pow(0.5, expected_cycles_sr));

    // Verify deadlock_abort_rates and deadlock_abort_latencies calculation using ComputeDeadlockAbortRates helper
    cc_estimator.ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail();
    cc_estimator.ComputeDeadlockAbortRates();

    auto dl_rates = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetDeadlockAbortRates(cc_estimator);
    ASSERT_EQ(dl_rates.size(), 2);
    EXPECT_DOUBLE_EQ(dl_rates[0]->GetConstantRate(), 1.0 - std::pow(0.5, expected_cycles_mr));
    EXPECT_DOUBLE_EQ(dl_rates[1]->GetConstantRate(), 1.0 - std::pow(0.5, expected_cycles_sr));

    auto dl_latencies = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetDeadlockAbortLatencies(cc_estimator);
    ASSERT_EQ(dl_latencies.size(), 2);
    ASSERT_NE(dl_latencies[0], nullptr);
    ASSERT_NE(dl_latencies[1], nullptr);

    auto add_success_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(add_success_latencies.size(), 2);
    ASSERT_NE(add_success_latencies[0], nullptr);
    ASSERT_NE(add_success_latencies[1], nullptr);

    auto phase_latencies_0 = cc_estimator.GetPhaseLatencies(txn_rw_mr);
    double shift_0 = phase_latencies_0.no_contention_phase_1 + phase_latencies_0.read_timestamp_marked;
    EXPECT_DOUBLE_EQ(dl_latencies[0]->GetAverage(), add_success_latencies[0]->GetAverage() + shift_0);

    auto phase_latencies_1 = cc_estimator.GetPhaseLatencies(txn_rw_sr);
    double shift_1 = phase_latencies_1.no_contention_phase_1 + phase_latencies_1.read_timestamp_marked;
    EXPECT_DOUBLE_EQ(dl_latencies[1]->GetAverage(), add_success_latencies[1]->GetAverage() + shift_1);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, ROAndRWMixDeadlockAndReadRefreshTest) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(5, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(5, 5);

    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);

    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo_local_srr, access_pattern_ro, "RO-Local");
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.5},
        {txn_rw, 0.5}
    };
    auto workload = std::make_shared<Workload>(100.0, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);
    std::vector<ValueAndProb<double>> error_patterns = { {300.0, 1.0} };

    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload, error_patterns);

    // Verify deadlock abort rate for RO transaction is exactly 0
    double ro_deadlock_abort_prob = cc_estimator.GetProbOfAbortDueToDeadlock(0);
    EXPECT_DOUBLE_EQ(ro_deadlock_abort_prob, 0.0);

    auto dl_rates = CockroachWithCCLatencyAndAbortEstimatorTestPeer::GetDeadlockAbortRates(cc_estimator);
    ASSERT_EQ(dl_rates.size(), 2);
    EXPECT_DOUBLE_EQ(dl_rates[0]->GetConstantRate(), 0.0);

    // Verify deadlock abort rate for RW transaction is non-zero (since there are WW conflicts)
    double rw_deadlock_abort_prob = cc_estimator.GetProbOfAbortDueToDeadlock(1);
    EXPECT_GT(rw_deadlock_abort_prob, 0.0);
    EXPECT_GT(dl_rates[1]->GetConstantRate(), 0.0);

    // Verify that the RO transaction can have additional success latencies due to read refreshes
    auto add_success_latencies = cc_estimator.GetAdditionalSuccessLatencies();
    ASSERT_EQ(add_success_latencies.size(), 2);
    EXPECT_GT(add_success_latencies[0]->GetAverage(), 0.0);
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, InjectableUncertaintyWindowTest) {
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    std::vector<TxnTypeAndData> txn_types = { {txn_rw, 1.0} };
    
    auto workload = std::make_shared<Workload>(1000, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    // No clock error scenario: relative clock error = 0.0
    std::vector<ValueAndProb<double>> error_patterns = { {0.0, 1.0} };
    
    // Injected uncertainty window = 100.0 ms
    CockroachWithCCLatencyAndAbortEstimator cc_estimator_custom(db_size, *workload, error_patterns, 100.0);
    auto trigger_cases_custom = cc_estimator_custom.GetProbOfReadRefreshTrigger(600.0, 100.0, OperationToExecute::READ, txn_rw);
    auto dist_custom = DistributionOfLatency(trigger_cases_custom);
    
    // Default uncertainty window = 500.0 ms (when omitted)
    CockroachWithCCLatencyAndAbortEstimator cc_estimator_default(db_size, *workload, error_patterns);
    auto trigger_cases_default = cc_estimator_default.GetProbOfReadRefreshTrigger(600.0, 500.0, OperationToExecute::READ, txn_rw);
    auto dist_default = DistributionOfLatency(trigger_cases_default);

    // Verify that both have non-zero average push latencies
    EXPECT_GT(dist_custom.GetAverage(), 0.0);
    EXPECT_GT(dist_default.GetAverage(), 0.0);

    // A smaller uncertainty window limits the maximum push size (50ms vs 250ms), 
    // so the average push latency for custom (100ms window) must be strictly less than default (500ms window).
    EXPECT_LT(dist_custom.GetAverage(), dist_default.GetAverage());
}

} // namespace performance

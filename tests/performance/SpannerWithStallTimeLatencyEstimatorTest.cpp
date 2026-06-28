#include <gtest/gtest.h>
#include "SpannerWithStallTimeLatencyEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>
#include <memory>
#include <vector>
#include <utility>

namespace performance {

class SpannerWithStallTimeLatencyEstimatorTest : public ::testing::Test {
protected:
    static PhaseConcurrentCounts CallGetPhaseConcurrentCounts(const SpannerWithStallTimeLatencyEstimator& estimator, const TxnType& txn_type, double arrival_rate_tps) {
        return estimator.GetPhaseConcurrentCounts(txn_type, arrival_rate_tps);
    }

    static BlockerLatencies CallGetAdditionalLatencyCausedByBlockerTxn(const SpannerWithStallTimeLatencyEstimator& estimator, const TxnType& txn_type) {
        return estimator.GetAdditionalLatencyCausedByBlockerTxn(txn_type);
    }

    static std::vector<ValueAndProb<double>> CallCalculateMaxLatencyDistribution(const std::vector<ValueAndProb<double>>& events) {
        return SpannerWithStallTimeLatencyEstimator::CalculateMaxLatencyDistribution(events);
    }

    static DistributionOfLatency CallConvolveLatencyDistributions(
        const std::vector<ValueAndProb<double>>& dist_read_locks,
        const std::vector<ValueAndProb<double>>& dist_write_locks) {
        return SpannerWithStallTimeLatencyEstimator::ConvolveLatencyDistributions(dist_read_locks, dist_write_locks);
    }

    static double CallCalculateAbortRate(
        const SpannerWithStallTimeLatencyEstimator& estimator,
        size_t blocked_idx,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateAbortRate(blocked_idx, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }

    static std::pair<std::vector<ValueAndProb<double>>, std::vector<ValueAndProb<double>>>
    CallCalculateReadAndWriteStallDistributions(
        const SpannerWithStallTimeLatencyEstimator& estimator,
        size_t blocked_idx,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateReadAndWriteStallDistributions(blocked_idx, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }

    static DistributionOfLatency CallCalculateSuccessLatencyDistribution(
        const SpannerWithStallTimeLatencyEstimator& estimator,
        size_t blocked_idx,
        double base_success_latency_ms,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateSuccessLatencyDistribution(blocked_idx, base_success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }
};

// 1. Verify that invalid category combinations throw std::invalid_argument when calculated during estimator initialization
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, InvalidCategoryThrows) {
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

// 2. Verify RO transaction latencies and abort probability (both should be constant and zero-aborted)
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, ROTransactionsVerification) {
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

// 5. Test GetPhaseConcurrentCounts function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, GetPhaseConcurrentCountsTest) {
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr(geo_mr, access_pattern_mr);

    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_sr_home(geo_sr, access_pattern_sr);

    DBSize db_size(3, 100);
    std::vector<TxnTypeAndData> txn_types = {
        {txn_mr, 0.5},
        {txn_sr_home, 0.5}
    };
    Workload workload(20, txn_types);
    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    // 1. For txn_mr at arrival rate = 10.0 tps:
    // - no_locks_1: 10 tps * 0.100s = 1.0 concurrent txns
    // - read_locks: 10 tps * 0.206s = 2.06 concurrent txns
    // - read_write_locks: 10 tps * 0.600s = 6.0 concurrent txns
    // - no_locks_2: 10 tps * 0.0s = 0.0 concurrent txns
    PhaseConcurrentCounts cc_mr = CallGetPhaseConcurrentCounts(estimator, txn_mr, 10.0);

    EXPECT_DOUBLE_EQ(cc_mr.no_locks_1_concurrent_txn_count, 1.0);
    EXPECT_DOUBLE_EQ(cc_mr.read_locks_concurrent_txn_count, 2.06);
    EXPECT_DOUBLE_EQ(cc_mr.read_write_locks_concurrent_txn_count, 6.0);
    EXPECT_DOUBLE_EQ(cc_mr.no_locks_2_concurrent_txn_count, 0.0);

    // 2. For txn_sr_home at arrival rate = 100.0 tps:
    // - no_locks_1: 100 tps * 0.006s (fallback read time) = 0.6 concurrent txns
    // - read_locks: 100 tps * (0.0s + 0.006s compute time) = 0.6 concurrent txns
    // - read_write_locks: 100 tps * 0.006s (fallback write time) = 0.6 concurrent txns
    // - no_locks_2: 100 tps * 0.0s = 0.0 concurrent txns
    PhaseConcurrentCounts cc_sr = CallGetPhaseConcurrentCounts(estimator, txn_sr_home, 100.0);

    EXPECT_DOUBLE_EQ(cc_sr.no_locks_1_concurrent_txn_count, 0.6);
    EXPECT_DOUBLE_EQ(cc_sr.read_locks_concurrent_txn_count, 0.6);
    EXPECT_DOUBLE_EQ(cc_sr.read_write_locks_concurrent_txn_count, 0.6);
    EXPECT_DOUBLE_EQ(cc_sr.no_locks_2_concurrent_txn_count, 0.0);
}

// 6. Test GetAdditionalLatencyCausedByBlockerTxn function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, GetAdditionalLatencyCausedByBlockerTxnTest) {
    DBSize db_size(3, 100);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr(geo_mr, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = { {txn_mr, 1.0} };
    Workload workload(10, txn_types);
    SpannerWithStallTimeLatencyEstimator estimator(db_size, workload);

    // Intuitively:
    // Spanner key MRR, MR, Remote has phase durations:
    // - only_read_locks (d_read) = 1.0 WRTT
    // - read_write_locks (d_write) = 3.0 WRTT
    //
    // Additional blocking latency caused:
    // - by read lock (RW conflict): expected delay is (d_read + d_write) / 2.0 = (1.0 + 3.0) / 2 = 2.0 WRTT
    // - by write lock (WR/WW conflicts): expected delay is d_write / 2.0 = 3.0 / 2 = 1.5 WRTT
    BlockerLatencies bl = CallGetAdditionalLatencyCausedByBlockerTxn(estimator, txn_mr);

    EXPECT_DOUBLE_EQ(bl.additional_latency_by_read_lock, 2.0);
    EXPECT_DOUBLE_EQ(bl.additional_latency_by_write_lock, 1.5);
}

// 7. Test CalculateMaxLatencyDistribution function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, CalculateMaxLatencyDistributionTest) {
    // Intuitively:
    // If we have two independent conflict events:
    // - Event 1: latency = 2.0, probability = 0.3
    // - Event 2: latency = 3.0, probability = 0.2
    //
    // The maximum latency is:
    // - 3.0 if Event 2 occurs -> prob = 0.2
    // - 2.0 if Event 2 does not occur, but Event 1 does -> prob = (1 - 0.2) * 0.3 = 0.24
    // - 0.0 if neither Event occurs -> prob = (1 - 0.2) * (1 - 0.3) = 0.8 * 0.7 = 0.56
    std::vector<ValueAndProb<double>> events = {
        {2.0, 0.3},
        {3.0, 0.2}
    };

    auto distribution = CallCalculateMaxLatencyDistribution(events);

    ASSERT_EQ(distribution.size(), 3);

    // Grouped and sorted in descending order
    EXPECT_DOUBLE_EQ(distribution[0].value, 3.0);
    EXPECT_DOUBLE_EQ(distribution[0].prob, 0.2);

    EXPECT_DOUBLE_EQ(distribution[1].value, 2.0);
    EXPECT_DOUBLE_EQ(distribution[1].prob, 0.24);

    EXPECT_DOUBLE_EQ(distribution[2].value, 0.0);
    EXPECT_DOUBLE_EQ(distribution[2].prob, 0.56);
}

// 8. Test ConvolveLatencyDistributions function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, ConvolveLatencyDistributionsTest) {
    // Intuitively:
    // If read locks stall distribution is: { (0.0, 0.7), (2.0, 0.3) }
    // And write locks stall distribution is: { (0.0, 0.8), (1.5, 0.2) }
    //
    // Joint convolved stall sum combinations:
    // - 0.0 + 0.0 = 0.0 -> prob = 0.7 * 0.8 = 0.56
    // - 0.0 + 1.5 = 1.5 -> prob = 0.7 * 0.2 = 0.14
    // - 2.0 + 0.0 = 2.0 -> prob = 0.3 * 0.8 = 0.24
    // - 2.0 + 1.5 = 3.5 -> prob = 0.3 * 0.2 = 0.06
    //
    // Scaling by kWRTTMs = 200 ms:
    // - 0.0 * 200 = 0.0 ms (prob 0.56)
    // - 1.5 * 200 = 300.0 ms (prob 0.14)
    // - 2.0 * 200 = 400.0 ms (prob 0.24)
    // - 3.5 * 200 = 700.0 ms (prob 0.06)
    //
    // Cumulative probabilities:
    // - 0.0 ms: 0.56
    // - 300.0 ms: 0.70
    // - 400.0 ms: 0.94
    // - 700.0 ms: 1.00
    //
    // Percentile expectations:
    // - 50% percentile (boundary 0.50) <= 0.56 -> 0.0 ms
    // - 75% percentile (boundary 0.75) <= 0.94 (since 0.75 > 0.70) -> 400.0 ms
    // - 90% percentile (boundary 0.90) <= 0.94 -> 400.0 ms
    // - 99% percentile (boundary 0.99) <= 1.00 -> 700.0 ms
    std::vector<ValueAndProb<double>> r_dist = { {0.0, 0.7}, {2.0, 0.3} };
    std::vector<ValueAndProb<double>> w_dist = { {0.0, 0.8}, {1.5, 0.2} };

    DistributionOfLatency joint_dist = CallConvolveLatencyDistributions(r_dist, w_dist);

    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.50), 0.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.75), 400.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.90), 400.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.99), 700.0);
}

// 9. Test CalculateAbortRate function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, CalculateAbortRateTest) {
    DBSize db_size(3, 100);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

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

    // blocker_blocked_conflict_matrix[blocker][blocked]:
    // Blocked is txn A (index 0), Blocker (Aborter) is txn B (index 1).
    // Conflict probabilities: prob_rw = 0.1, prob_wr = 0.2, prob_ww = 0.3
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(2, std::vector<ConflictProbability>(2));
    blocker_blocked_conflict_matrix[0][1] = {0.1, 0.2, 0.3};

    // Blocker B concurrent counts:
    // - no_locks_1: 2.0
    // - read_locks: 3.0
    // - read_write_locks: 4.0
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(2);
    txn_concurrent_counts[1] = {2.0, 3.0, 4.0, 0.0};

    // Intuitively:
    // Blocked txn A (index 0) has lock durations:
    // - time_to_our_read_locks = 0.0
    // - time_to_our_write_locks = 0.0
    //
    // Aborter txn B (index 1) has lock durations:
    // - no_locks_phase_1 (d1) = 0.5
    // - only_read_locks (d_read) = 1.0
    //
    // Threat to our read locks (held reads blocked by aborter write request -> RW conflict):
    // - pct_p1_to_write = max(0, 0.5 - max(0, 0 - 1)) / 0.5 = 1.0
    // - pct_read_to_write = max(0, 1 - 0) / 1.0 = 1.0
    // - count_threatening_reads = 2.0 * 1.0 + 3.0 * 1.0 = 5.0
    // - survival prob = (1 - 0.1)^5 = 0.9^5 = 0.59049
    //
    // Threat to our write locks (held writes blocked by aborter read request -> WR conflict):
    // - pct_p1_to_read = max(0, 0.5 - 0) / 0.5 = 1.0
    // - count_threatening_writes_wr = 2.0 * 1.0 = 2.0
    // - survival prob = (1 - 0.2)^2 = 0.8^2 = 0.64
    //
    // Threat to our write locks (held writes blocked by aborter write request -> WW conflict):
    // - pct_p1_to_write_ww = max(0, 0.5 - max(0, 0 - 1)) / 0.5 = 1.0
    // - pct_read_to_write_ww = max(0, 1 - 0) / 1.0 = 1.0
    // - count_threatening_writes_ww = 2.0 * 1.0 + 3.0 * 1.0 = 5.0
    // - survival prob = (1 - 0.3)^5 = 0.7^5 = 0.16807
    //
    // Overall survival probability:
    // - 0.59049 * 0.64 * 0.16807 = 0.063516
    // Expected abort rate = 1.0 - 0.063516 = 0.936484
    double abort_rate = CallCalculateAbortRate(estimator, 0, txn_concurrent_counts, blocker_blocked_conflict_matrix);

    EXPECT_NEAR(abort_rate, 0.936484, 1e-5);
}

// 10. Test CalculateReadAndWriteStallDistributions function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, CalculateReadAndWriteStallDistributionsTest) {
    DBSize db_size(3, 100);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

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

    // blocker_blocked_conflict_matrix[blocker][blocked]:
    // Blocked is A (index 0), Blocker is B (index 1).
    // Conflict probabilities: prob_rw = 0.4, prob_wr = 0.5, prob_ww = 0.6
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(2, std::vector<ConflictProbability>(2));
    blocker_blocked_conflict_matrix[1][0] = {0.4, 0.5, 0.6};

    // Blocker B concurrent counts:
    // - read_locks: 1.0
    // - read_write_locks: 2.0
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(2);
    txn_concurrent_counts[1] = {0.0, 1.0, 2.0, 0.0};

    // Intuitively:
    // Blocker B (index 1) MRR, MR, Remote has lock durations: d_read = 1.0, d_write = 3.0
    // Blocker RW delay: (1.0 + 3.0) / 2 = 2.0 WRTT
    // Blocker WR/WW delay: 3.0 / 2 = 1.5 WRTT
    //
    // Conflict probabilities blocker B, blocked A:
    // - prob_rw_conflict = 1.0 - (1 - 0.4)^(1.0 + 2.0) = 1.0 - 0.216 = 0.784
    // - prob_wr_conflict = 1.0 - (1 - 0.5)^2.0 = 0.75
    // - prob_ww_conflict = 1.0 - (1 - 0.6)^2.0 = 0.84
    //
    // Read lock stall distribution (WR conflict):
    // - 1.5 WRTT delay occurs with probability = prob_wr_conflict = 0.75
    // - 0.0 WRTT delay occurs with remaining probability = 0.25
    //
    // Write lock stall distribution:
    // - RW conflict: delay = 2.0 WRTT, prob = 0.784
    // - WW conflict: delay = 1.5 WRTT, prob = 0.84
    // Max of these events (since 2.0 > 1.5):
    // - max = 2.0 if RW occurs -> prob = 0.784
    // - max = 1.5 if RW does not occur, but WW does -> prob = (1 - 0.784) * 0.84 = 0.18144
    // - max = 0.0 if neither occurs -> prob = (1 - 0.784) * (1 - 0.84) = 0.03456
    auto [r_stall, w_stall] = CallCalculateReadAndWriteStallDistributions(
        estimator, 0, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    ASSERT_EQ(r_stall.size(), 2);
    EXPECT_DOUBLE_EQ(r_stall[0].value, 1.5);
    EXPECT_DOUBLE_EQ(r_stall[0].prob, 0.75);
    EXPECT_DOUBLE_EQ(r_stall[1].value, 0.0);
    EXPECT_DOUBLE_EQ(r_stall[1].prob, 0.25);

    ASSERT_EQ(w_stall.size(), 3);
    EXPECT_DOUBLE_EQ(w_stall[0].value, 2.0);
    EXPECT_DOUBLE_EQ(w_stall[0].prob, 0.784);
    EXPECT_DOUBLE_EQ(w_stall[1].value, 1.5);
    EXPECT_NEAR(w_stall[1].prob, 0.18144, 1e-6);
    EXPECT_DOUBLE_EQ(w_stall[2].value, 0.0);
    EXPECT_NEAR(w_stall[2].prob, 0.03456, 1e-6);
}

// 11. Test CalculateSuccessLatencyDistribution function
TEST_F(SpannerWithStallTimeLatencyEstimatorTest, CalculateSuccessLatencyDistributionTest) {
    DBSize db_size(3, 100);
    FixedUniformTxnRegionalDataAccessPattern reg_pattern(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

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

    // blocker_blocked_conflict_matrix[blocker][blocked]:
    // Blocked is A (index 0), Blocker is B (index 1).
    // Conflict probabilities: prob_rw = 0.4, prob_wr = 0.5, prob_ww = 0.6
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(2, std::vector<ConflictProbability>(2));
    blocker_blocked_conflict_matrix[1][0] = {0.4, 0.5, 0.6};

    // Blocker concurrent counts:
    // - read_locks: 1.0
    // - read_write_locks: 2.0
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(2);
    txn_concurrent_counts[1] = {0.0, 1.0, 2.0, 0.0};

    // Intuitively:
    // Base success latency = 18.0 ms
    // Read stall distribution = { (0.0, 0.25), (1.5, 0.75) }
    // Write stall distribution = { (0.0, 0.03456), (1.5, 0.18144), (2.0, 0.784) }
    //
    // Joint convolved distribution (scaled by 200 ms and shifted by 18.0 ms):
    // - 0.0 + 0.0 = 0.0 -> scaled = 0.0 ms -> shifted = 18.0 ms (prob = 0.25 * 0.03456 = 0.00864)
    // - 0.0 + 1.5 = 1.5 -> scaled = 300.0 ms -> shifted = 318.0 ms (prob = 0.25 * 0.18144 = 0.04536)
    // - 0.0 + 2.0 = 2.0 -> scaled = 400.0 ms -> shifted = 418.0 ms (prob = 0.25 * 0.784 = 0.196)
    // - 1.5 + 0.0 = 1.5 -> scaled = 300.0 ms -> shifted = 318.0 ms (prob = 0.75 * 0.03456 = 0.02592)
    // - 1.5 + 1.5 = 3.0 -> scaled = 600.0 ms -> shifted = 618.0 ms (prob = 0.75 * 0.18144 = 0.13608)
    // - 1.5 + 2.0 = 3.5 -> scaled = 700.0 ms -> shifted = 718.0 ms (prob = 0.75 * 0.784 = 0.588)
    //
    // Unique outcomes:
    // - 18.0 ms: prob = 0.00864 (cumulative: 0.00864)
    // - 318.0 ms: prob = 0.04536 + 0.02592 = 0.07128 (cumulative: 0.07992)
    // - 418.0 ms: prob = 0.196 (cumulative: 0.27592)
    // - 618.0 ms: prob = 0.13608 (cumulative: 0.412)
    // - 718.0 ms: prob = 0.588 (cumulative: 1.00)
    //
    // Percentiles (valid boundaries: 0.25, 0.50, 0.75, 0.90, 0.99, 1.0):
    // - 25% percentile (boundary 0.25) <= 0.27592 (since 0.25 > 0.07992) -> 418.0 ms
    // - 50% percentile (boundary 0.50) <= 1.00 (since 0.50 > 0.412) -> 718.0 ms
    // - 90% percentile (boundary 0.90) <= 1.00 -> 718.0 ms
    DistributionOfLatency dist = CallCalculateSuccessLatencyDistribution(
        estimator, 0, 18.0, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.25), 418.0);
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.50), 718.0);
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.90), 718.0);
}

}

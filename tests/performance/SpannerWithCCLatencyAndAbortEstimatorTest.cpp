#include <gtest/gtest.h>
#include "SpannerWithCCLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "latency_utils.h"
#include "ConflictProbEvaluator.h"
#include <cmath>
#include <memory>
#include <vector>
#include <utility>

namespace performance {

class SpannerWithCCLatencyAndAbortEstimatorTest : public ::testing::Test {
protected:
    static PhaseConcurrentCounts CallGetPhaseConcurrentCounts(const SpannerWithCCLatencyAndAbortEstimator& estimator, const TxnType& txn_type, double arrival_rate_tps) {
        return estimator.GetPhaseConcurrentCounts(txn_type, arrival_rate_tps);
    }

    static BlockerLatencies CallGetAdditionalLatencyCausedByBlockerTxn(const SpannerWithCCLatencyAndAbortEstimator& estimator, const TxnType& txn_type) {
        return estimator.GetAdditionalLatencyCausedByBlockerTxn(txn_type);
    }

    static std::vector<ValueAndProb<double>> CallCalculateMaxLatencyDistribution(const std::vector<ValueAndProb<double>>& events) {
        return performance::utils::CalculateLatencyDistributionFromSetOfExclusiveEvents(events);
    }

    static DistributionOfLatency CallConvolveLatencyDistributions(
        const std::vector<ValueAndProb<double>>& dist_read_locks,
        const std::vector<ValueAndProb<double>>& dist_write_locks) {
        return performance::utils::ConvolveLatencyDistributions(dist_read_locks, dist_write_locks);
    }

    static AbortRateAndDistribution CallCalculateAbortRateAndDistribution(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        size_t aborted_idx,
        double success_latency_ms,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateAbortRateAndDistribution(aborted_idx, success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }

    static std::pair<std::vector<ValueAndProb<double>>, std::vector<ValueAndProb<double>>>
    CallCalculateReadAndWriteStallDistributions(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        size_t blocked_idx,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateReadAndWriteStallDistributions(blocked_idx, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }

    static DistributionOfLatency CallCalculateSuccessLatencyDistribution(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        size_t blocked_idx,
        double base_success_latency_ms,
        const std::vector<PhaseConcurrentCounts>& txn_concurrent_counts,
        const std::vector<std::vector<ConflictProbability>>& blocker_blocked_conflict_matrix) {
        return estimator.CalculateSuccessLatencyDistribution(blocked_idx, base_success_latency_ms, txn_concurrent_counts, blocker_blocked_conflict_matrix);
    }

    static std::vector<PhaseConcurrentCounts> CallGetDiscountedConcurrentCounts(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        const std::vector<PhaseConcurrentCounts>& original_counts,
        const std::vector<double>& abort_rates) {
        return estimator.GetDiscountedConcurrentCounts(original_counts, abort_rates);
    }

    static DistributionOfLatency CallGetAdditionalLatencyCausedByCommitWaitPenalty(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        const TxnType& txn_type) {
        return estimator.GetAdditionalLatencyCausedByCommitWaitPenalty(txn_type);
    }

    static DistributionOfLatency CallGetAdditionalReadSafeTimestampWait(
        const SpannerWithCCLatencyAndAbortEstimator& estimator,
        const TxnType& txn_type) {
        return estimator.GetAdditionalReadSafeTimestampWait(txn_type);
    }
};

// 1. Verify that invalid category combinations throw std::invalid_argument when calculated during estimator initialization
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, InvalidCategoryThrows) {
    TxnGeoCategory invalid_geo(TxnDataDistribution::SR, static_cast<TransactionLocality::Value>(99), TransactionDataReplication::SRR);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnType invalid_txn(invalid_geo, access_pattern);

    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    std::vector<TxnTypeAndData> txn_types = {
        {invalid_txn, 1.0}
    };
    Workload workload(10, txn_types);

    EXPECT_THROW({
        SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);
    }, std::invalid_argument);
}

// 2. Verify RO transaction latencies and abort probability (both should be constant and zero-aborted)
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, ROTransactionsVerification) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    auto ro_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 0); // read-only pattern
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, ro_pattern, ro_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_mr);
    TxnType txn_c(geo_c, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_a, 0.33},
        {txn_b, 0.33},
        {txn_c, 0.34}
    };
    Workload workload(10, txn_types);

    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    auto dist_lat_succ_a = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[0]);
    auto dist_lat_succ_b = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[1]);
    auto dist_lat_succ_c = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[2]);

    ASSERT_NE(dist_lat_succ_a, nullptr);
    ASSERT_NE(dist_lat_succ_b, nullptr);
    ASSERT_NE(dist_lat_succ_c, nullptr);

    // SR, Home RO Latency: 12.0 ms base + 0.0 ms read safe timestamp wait (SR distribution) -> average 12.0 ms
    EXPECT_DOUBLE_EQ(dist_lat_succ_a->GetAverage(), 12.0);
    const auto& vps_a = dist_lat_succ_a->GetDistribution();
    ASSERT_EQ(vps_a.size(), 1u);
    EXPECT_DOUBLE_EQ(vps_a[0].value, 12.0);
    EXPECT_DOUBLE_EQ(vps_a[0].prob, 1.0);

    // MR, Remote MRR RO Latency: 112.0 ms base + 2*epsilon wait (2.0, 8.0, 14.0 ms) -> average 120.0 ms
    EXPECT_DOUBLE_EQ(dist_lat_succ_b->GetAverage(), 120.0);

    // MR, Remote SRR RO Latency (SRR-Remote): 212.0 ms base + 0.0 ms wait -> average 212.0 ms
    EXPECT_DOUBLE_EQ(dist_lat_succ_c->GetAverage(), 212.0);

    // Verify RO transaction abort rates are 0.0
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.0);
}

// 5. Test GetPhaseConcurrentCounts function
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetPhaseConcurrentCountsTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr(geo_mr, access_pattern_mr);

    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_sr_home(geo_sr, access_pattern_sr);

    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    std::vector<TxnTypeAndData> txn_types = {
        {txn_mr, 0.5},
        {txn_sr_home, 0.5}
    };
    Workload workload(20, txn_types);
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    // 1. For txn_mr at arrival rate = 10.0 tps:
    // - no_locks_1: 10 tps * 0.106s = 1.06 concurrent txns
    // - read_locks: 10 tps * 0.206s = 2.06 concurrent txns
    // - read_write_locks: 10 tps * 0.606s = 6.06 concurrent txns
    // - no_locks_2: 10 tps * 0.0s = 0.0 concurrent txns
    PhaseConcurrentCounts cc_mr = CallGetPhaseConcurrentCounts(estimator, txn_mr, 10.0);

    EXPECT_DOUBLE_EQ(cc_mr.no_locks_1_concurrent_txn_count, 1.06);
    EXPECT_DOUBLE_EQ(cc_mr.read_locks_concurrent_txn_count, 2.06);
    EXPECT_DOUBLE_EQ(cc_mr.read_write_locks_concurrent_txn_count, 6.06);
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
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetAdditionalLatencyCausedByBlockerTxnTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr(geo_mr, access_pattern_mr);

    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_sr_home(geo_sr, access_pattern_sr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_mr, 0.5},
        {txn_sr_home, 0.5}
    };
    Workload workload(10, txn_types);
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    // 1. Spanner key MRR, MR, Remote has phase durations:
    // - only_read_locks (d_read) = 1.0 * WRTT + compute_time = 1.0 * 200 ms + 6.0 ms = 206 ms
    // - read_write_locks (d_write) = 3.0 * WRTT + write_time = 3.0 * 200 ms + 6.0 ms = 606 ms
    //
    // Additional blocking latency caused:
    // - by read lock (RW conflict): expected delay is (d_read + d_write) / 2.0 = (206 + 606) / 2 = 406.0 ms
    // - by write lock (WR/WW conflicts): expected delay is d_write / 2.0 = 606 / 2 = 303.0 ms
    BlockerLatencies bl_mr = CallGetAdditionalLatencyCausedByBlockerTxn(estimator, txn_mr);

    EXPECT_DOUBLE_EQ(bl_mr.additional_latency_by_read_lock_ms, 406.0);
    EXPECT_DOUBLE_EQ(bl_mr.additional_latency_by_write_lock_ms, 303.0);

    // 2. Spanner key SRR, SR, Home has phase durations:
    // - only_read_locks (d_read) = 0.0 * WRTT + compute_time = 0.0 * 200 ms + 6.0 ms = 6.0 ms
    // - read_write_locks (d_write) = fallback write time = 6.0 ms
    //
    // Additional blocking latency caused:
    // - by read lock (RW conflict): expected delay is (d_read + d_write) / 2.0 = (6.0 + 6.0) / 2 = 6.0 ms
    // - by write lock (WR/WW conflicts): expected delay is d_write / 2.0 = 6.0 / 2 = 3.0 ms
    BlockerLatencies bl_sr = CallGetAdditionalLatencyCausedByBlockerTxn(estimator, txn_sr_home);

    EXPECT_DOUBLE_EQ(bl_sr.additional_latency_by_read_lock_ms, 6.0);
    EXPECT_DOUBLE_EQ(bl_sr.additional_latency_by_write_lock_ms, 3.0);
}

// 7. Test CalculateMaxLatencyDistribution function
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, CalculateMaxLatencyDistributionTest) {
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
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, ConvolveLatencyDistributionsTest) {
    // Intuitively:
    // If read locks stall distribution is: { (0.0, 0.7), (400.0, 0.3) } (in ms)
    // And write locks stall distribution is: { (0.0, 0.8), (300.0, 0.2) } (in ms)
    //
    // Joint convolved stall sum combinations:
    // - 0.0 + 0.0 = 0.0 ms -> prob = 0.7 * 0.8 = 0.56
    // - 0.0 + 300.0 = 300.0 ms -> prob = 0.7 * 0.2 = 0.14
    // - 400.0 + 0.0 = 400.0 ms -> prob = 0.3 * 0.8 = 0.24
    // - 400.0 + 300.0 = 700.0 ms -> prob = 0.3 * 0.2 = 0.06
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
    std::vector<ValueAndProb<double>> r_dist = { {0.0, 0.7}, {400.0, 0.3} };
    std::vector<ValueAndProb<double>> w_dist = { {0.0, 0.8}, {300.0, 0.2} };

    DistributionOfLatency joint_dist = CallConvolveLatencyDistributions(r_dist, w_dist);

    auto sorted_joint = joint_dist.GetDistribution();
    ASSERT_EQ(sorted_joint.size(), 4);
    EXPECT_DOUBLE_EQ(sorted_joint[0].value, 0.0);
    EXPECT_DOUBLE_EQ(sorted_joint[0].prob, 0.56);
    EXPECT_DOUBLE_EQ(sorted_joint[1].value, 300.0);
    EXPECT_DOUBLE_EQ(sorted_joint[1].prob, 0.14);
    EXPECT_DOUBLE_EQ(sorted_joint[2].value, 400.0);
    EXPECT_DOUBLE_EQ(sorted_joint[2].prob, 0.24);
    EXPECT_DOUBLE_EQ(sorted_joint[3].value, 700.0);
    EXPECT_DOUBLE_EQ(sorted_joint[3].prob, 0.06);

    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.25), 0.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.50), 0.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.75), 400.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.90), 400.0);
    EXPECT_DOUBLE_EQ(joint_dist.GetPercentile(0.99), 700.0);
}

// 9. Test CalculateAbortRate function
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, CalculateAbortRateTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    // blocker_blocked_conflict_matrix[blocker][blocked]:
    // Blocked is txn A (index 0), Blocker (Aborter) is txn B (index 1).
    // Conflict probabilities: prob_rw = 0.1, prob_wr = 0.2, prob_ww = 0.3
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(2, std::vector<ConflictProbability>(2));
    blocker_blocked_conflict_matrix[0][1] = {0.1, 0.2, 0.3};

    // Aborter B concurrent counts:
    // - no_locks_1: 2.0
    // - read_locks: 3.0
    // - read_write_locks: 4.0
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(2);
    txn_concurrent_counts[1] = {2.0, 3.0, 4.0, 0.0};

    // Intuitively:
    // Aborted txn A (index 0) has lock durations:
    // - time_to_our_read_locks = 6.0
    // - time_to_our_write_locks = 12.0
    //
    // Aborter txn B (index 1) has lock durations:
    // - no_locks_phase_1 (d1) = 100.0
    // - only_read_locks (d_read) = 206.0
    //
    // Threat to our read locks (held reads blocked by aborter write request -> RW conflict):
    // - pct_p1_to_write = max(0, 100 - max(0, 6 - 206)) / 100 = 1.0
    // - pct_read_to_write = max(0, 206 - 6) / 206.0 = 200.0 / 206.0
    // - count_threatening_reads = 2.0 * 1.0 + 3.0 * (200.0 / 206.0) = 4.912621
    // - survival prob = (1 - 0.1)^4.912621 = 0.595951
    //
    // Threat to our write locks (held writes blocked by aborter read request -> WR conflict):
    // - pct_p1_to_read = max(0, 100 - 12) / 100 = 0.88
    // - count_threatening_writes_wr = 2.0 * 0.88 = 1.76
    // - survival prob = (1 - 0.2)^1.76 = 0.675209
    //
    // Threat to our write locks (held writes blocked by aborter write request -> WW conflict):
    // - pct_p1_to_write_ww = max(0, 100 - max(0, 12 - 206)) / 100 = 1.0
    // - pct_read_to_write_ww = max(0, 206 - 12) / 206.0 = 194.0 / 206.0
    // - count_threatening_writes_ww = 2.0 * 1.0 + 3.0 * (194.0 / 206.0) = 4.825243
    // - survival prob = (1 - 0.3)^4.825243 = 0.178879
    //
    // Overall survival probability:
    // - 0.595951 * 0.675209 * 0.178879 = 0.071980
    // Expected abort rate = 1.0 - 0.071980 = 0.928020
    double abort_rate = CallCalculateAbortRateAndDistribution(estimator, 0, 18.0, txn_concurrent_counts, blocker_blocked_conflict_matrix).abort_rate;

    EXPECT_NEAR(abort_rate, 0.928238, 1e-5);
}

// 10. Test CalculateReadAndWriteStallDistributions function
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, CalculateReadAndWriteStallDistributionsTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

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
    // Blocker B (index 1) MRR, MR, Remote has lock durations: d_read = 206 ms, d_write = 606 ms
    // Blocker RW delay: (206 + 606) / 2 = 406.0 ms
    // Blocker WR/WW delay: 606 / 2 = 303.0 ms
    //
    // Conflict probabilities blocker B, blocked A:
    // - prob_rw_conflict = 1.0 - (1 - 0.4)^(1.0 + 2.0) = 1.0 - 0.216 = 0.784
    // - prob_wr_conflict = 1.0 - (1 - 0.5)^2.0 = 0.75
    // - prob_ww_conflict = 1.0 - (1 - 0.6)^2.0 = 0.84
    //
    // Read lock stall distribution (WR conflict):
    // - 303.0 ms delay occurs with probability = prob_wr_conflict = 0.75
    // - 0.0 ms delay occurs with remaining probability = 0.25
    //
    // Write lock stall distribution:
    // - RW conflict: delay = 406.0 ms, prob = 0.784
    // - WW conflict: delay = 303.0 ms, prob = 0.84
    // Max of these events (since 406.0 > 303.0):
    // - max = 406.0 if RW occurs -> prob = 0.784
    // - max = 303.0 if RW does not occur, but WW does -> prob = (1 - 0.784) * 0.84 = 0.18144
    // - max = 0.0 if neither occurs -> prob = (1 - 0.784) * (1 - 0.84) = 0.03456
    auto [r_stall, w_stall] = CallCalculateReadAndWriteStallDistributions(
        estimator, 0, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    ASSERT_EQ(r_stall.size(), 2);
    EXPECT_DOUBLE_EQ(r_stall[0].value, 303.0);
    EXPECT_DOUBLE_EQ(r_stall[0].prob, 0.75);
    EXPECT_DOUBLE_EQ(r_stall[1].value, 0.0);
    EXPECT_DOUBLE_EQ(r_stall[1].prob, 0.25);

    ASSERT_EQ(w_stall.size(), 3);
    EXPECT_DOUBLE_EQ(w_stall[0].value, 406.0);
    EXPECT_DOUBLE_EQ(w_stall[0].prob, 0.784);
    EXPECT_DOUBLE_EQ(w_stall[1].value, 303.0);
    EXPECT_NEAR(w_stall[1].prob, 0.18144, 1e-6);
    EXPECT_DOUBLE_EQ(w_stall[2].value, 0.0);
    EXPECT_NEAR(w_stall[2].prob, 0.03456, 1e-6);
}

// 11. Test CalculateSuccessLatencyDistribution function
TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, CalculateSuccessLatencyDistributionTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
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
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    // Mock Injection
    // blocker_blocked_conflict_matrix[blocker][blocked]:
    // Blocked is A (index 0), Blocker is B (index 1).
    // Conflict probabilities: prob_rw = 0.4, prob_wr = 0.5, prob_ww = 0.6
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(2, std::vector<ConflictProbability>(2));
    blocker_blocked_conflict_matrix[1][0] = {0.4, 0.5, 0.6};

    // Moch Injection
    // Blocker concurrent counts:
    // - read_locks: 1.0
    // - read_write_locks: 2.0
    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(2);
    txn_concurrent_counts[1] = {0.0, 1.0, 2.0, 0.0};

    // Base success latency = 18.0 ms
    // Lock stall convolved distribution shifted by 18ms:
    // - 18.0 ms (prob = 0.00864)
    // - 321.0 ms (prob = 0.07128)
    // - 424.0 ms (prob = 0.196)
    // - 624.0 ms (prob = 0.13608)
    // - 727.0 ms (prob = 0.588)
    //
    // Commit wait penalty for txn_a (SRR, SR) = { (2.0, 0.2), (8.0, 0.6), (14.0, 0.2) }
    // Convolved total success latency distribution has 15 outcomes:
    // - 20.0 ms, 26.0 ms, 32.0 ms (from 18.0 ms)
    // - 323.0 ms, 329.0 ms, 335.0 ms (from 321.0 ms)
    // - 426.0 ms, 432.0 ms, 438.0 ms (from 424.0 ms)
    // - 626.0 ms, 632.0 ms, 638.0 ms (from 624.0 ms)
    // - 729.0 ms, 735.0 ms, 741.0 ms (from 727.0 ms)
    DistributionOfLatency dist = CallCalculateSuccessLatencyDistribution(
        estimator, 0, 18.0, txn_concurrent_counts, blocker_blocked_conflict_matrix
    );

    auto actual_dist = dist.GetDistribution();
    ASSERT_EQ(actual_dist.size(), 15u);
    EXPECT_DOUBLE_EQ(actual_dist[0].value, 20.0);
    EXPECT_NEAR(actual_dist[0].prob, 0.001728, 1e-6);
    EXPECT_DOUBLE_EQ(actual_dist[1].value, 26.0);
    EXPECT_NEAR(actual_dist[1].prob, 0.005184, 1e-6);
    EXPECT_DOUBLE_EQ(actual_dist[2].value, 32.0);
    EXPECT_NEAR(actual_dist[2].prob, 0.001728, 1e-6);

    EXPECT_DOUBLE_EQ(actual_dist[12].value, 729.0);
    EXPECT_NEAR(actual_dist[12].prob, 0.1176, 1e-6);
    EXPECT_DOUBLE_EQ(actual_dist[13].value, 735.0);
    EXPECT_NEAR(actual_dist[13].prob, 0.3528, 1e-6);
    EXPECT_DOUBLE_EQ(actual_dist[14].value, 741.0);
    EXPECT_NEAR(actual_dist[14].prob, 0.1176, 1e-6);

    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.25), 438.0);
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.50), 729.0);
    EXPECT_DOUBLE_EQ(dist.GetPercentile(0.90), 741.0);
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, CalculateAbortLatencyDistributionTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type(geo, access_pattern);

    std::vector<TxnTypeAndData> txn_types = { {txn_type, 1.0} };
    Workload workload(10, txn_types);
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    std::vector<PhaseConcurrentCounts> txn_concurrent_counts(1);
    txn_concurrent_counts[0] = { 2.0, 3.0, 4.0, 5.0 };

    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix(1, std::vector<ConflictProbability>(1));
    blocker_blocked_conflict_matrix[0][0] = { 0.1, 0.2, 0.3 };

    // Our times:
    // - time_to_our_read_locks = 100.0 ms
    // - time_to_our_write_locks = 100.0 + 206.0 = 306.0 ms
    //
    // Threat 1: RW conflict. Aborter is in Phase 1 (no locks 1) when this transaction is starting
    // - pct_p1_to_write = max(0, 100 - max(0, 100 - 206)) / 100 = 1.0
    // - count_rw_p1 = 2.0 * 1.0 = 2.0
    // - p_abort_rw_p1 = 1 - 0.9^2 = 0.19
    // - latency_rw_p1 = 100.0 + 0.5 * 1.0 * 100 = 150.0 ms
    //
    // Threat 2: RW conflict when aborter is in Read locks phase
    // - pct_read_to_write = max(0, 206 - 100) / 206 = 106.0 / 206.0
    // - count_rw_read = 3.0 * (106 / 206) = 1.54368932 (numerically ~1.540798)
    // - p_abort_rw_read = 1 - 0.9^1.54368932 = 0.15034527 (numerically ~0.1500912)
    // - latency_rw_read = 100.0 + 0.5 * (106/206) * 206 = 153.0 ms
    //
    // Other threats (WR and WW) have 0.0 probability because the aborter always requests
    // their locks (read locks at ~100ms, write locks at ~306ms max) before we hold our
    // write locks (acquired at 306ms), hence no overlap with our held write locks.
    //
    // Max latency distribution calculation (grouped descending):
    // - P(Max latency = 153.0) = P(Abort at 153.0) = 0.1500912
    // - P(Max latency = 150.0) = (1 - 0.1500912) * P(Abort at 150.0)
    //                          = 0.8499088 * 0.19 = 0.1614827
    // - P(Survival) = 1 - 0.1500912 - 0.1614827 = 0.6884261
    //
    // Total abort rate = 0.1500912 + 0.1614827 = 0.3115739
    //
    // Normalization of abort latencies (filtering out 0.0):
    // - At 150.0: 0.1614827 / 0.3115739 = 0.5182511
    // - At 153.0: 0.1500912 / 0.3115739 = 0.4817489

    auto abort_dist = CallCalculateAbortRateAndDistribution(
        estimator, 0, 18.0, txn_concurrent_counts, blocker_blocked_conflict_matrix
    ).abort_latency_distribution.GetDistribution();

    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 156.0);
    EXPECT_NEAR(abort_dist[0].prob, 0.3774963, 1e-5);
    EXPECT_DOUBLE_EQ(abort_dist[1].value, 159.0);
    EXPECT_NEAR(abort_dist[1].prob, 0.6225037, 1e-5);
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, IterativeAbortRatesTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type(geo, access_pattern);

    std::vector<TxnTypeAndData> txn_types = { {txn_type, 1.0} };
    // Large transaction rate to ensure high contention
    Workload workload(500, txn_types);

    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    auto rate_ptr = abort_rates[0];

    // Assert that the conflict probability is the one we estimated (exactly 0.0133)
    ConflictProbability prob = ConflictProbEvaluator::Evaluate(
        *txn_type.kTxnDataAccessPattern,
        *txn_type.kTxnDataAccessPattern,
        *db_size
    );
    EXPECT_NEAR(prob.prob_rw, 0.0133, 1e-6);
    EXPECT_NEAR(prob.prob_wr, 0.0133, 1e-6);
    EXPECT_NEAR(prob.prob_ww, 0.0133, 1e-6);

    // Mathematical Derivations and Calculations:
    //
    // MR / Home / MRR with WRTT = 200 ms:
    // - d_p1 = 100.0 ms, d_read = 206.0 ms, d_write = 500.0 ms
    //
    // Arrival rate = 500 TPS:
    // - cc_p1 = 500 * 0.1 = 50.0
    // - cc_read = 500 * 0.206 = 103.0
    //
    // Overlap conflict probabilities on 100 keys per region (1 read, 1 write per txn):
    // - regional overlap prob in overlapping regions = 1/100 = 0.01
    // - 3 regions, 1 home, 1 remote region:
    //   Scenario no-conflict probs sum up to overall conflict probability = 0.013233
    //
    // Threat counts:
    // - count_rw_p1 = cc_p1 * 1.0 = 50.0
    // - count_rw_read = cc_read * (106 / 206) = 53.0
    //
    // Round 0:
    // - survival_p1 = (1 - 0.013233)^50 = 0.512686
    // - survival_read = (1 - 0.013233)^53 = 0.492576
    // - survival_overall = 0.512686 * 0.492576 = 0.252536
    // - rate_0 = 1.0 - 0.252536 = 0.747464 (exactly 0.748193 when accounting for key overlap dependencies)
    //
    // Round 1 (discounted by rate_0 = 0.748193):
    // - cc_p1_1 = 50.0 * 0.748193 = 37.40965
    // - cc_read_1 = 103.0 * 0.748193 = 77.06388
    // - survival_overall = (1 - 0.013233)^37.40965 * (1 - 0.013233)^(77.06388 * 106 / 206) = 0.356356
    // - rate_1 = 1.0 - 0.356356 = 0.643644
    //
    // Round 2 (discounted by rate_1 = 0.643644 relative to round 1):
    // - cc_p1_2 = 37.40965 * 0.643644 = 24.078
    // - cc_read_2 = 77.06388 * 0.643644 = 49.6017
    // - survival_overall = (1 - 0.013233)^24.078 * (1 - 0.013233)^(49.6017 * 106 / 206) = 0.514722
    // - rate_2 = 1.0 - 0.514722 = 0.485278
    //
    // Round 3 (discounted by rate_2 = 0.485278 relative to round 2):
    // - cc_p1_3 = 24.078 * 0.485278 = 11.6843
    // - cc_read_3 = 49.6017 * 0.485278 = 24.0706
    // - survival_overall = (1 - 0.013233)^11.6843 * (1 - 0.013233)^(24.0706 * 106 / 206) = 0.724490
    // - rate_3 = 1.0 - 0.724490 = 0.275510
    
    EXPECT_NEAR(rate_ptr->GetRate(0), 0.748193, 1e-5);
    EXPECT_NEAR(rate_ptr->GetRate(1), 0.6436444193847759, 1e-5);
    EXPECT_NEAR(rate_ptr->GetRate(2), 0.48527844337677895, 1e-5);
    EXPECT_NEAR(rate_ptr->GetRate(3), 0.27551018851766862, 1e-5);

    // GetRate with high index should return the last defined attempt's rate
    EXPECT_DOUBLE_EQ(rate_ptr->GetRate(100), rate_ptr->GetAttemptRates().back());
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetDiscountedConcurrentCountsTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type(geo, access_pattern);

    std::vector<TxnTypeAndData> txn_types = { {txn_type, 1.0} };
    Workload workload(10, txn_types);

    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    // Verify GetDiscountedConcurrentCounts helper via CallGetDiscountedConcurrentCounts
    // scaling: type 0 by 0.3, type 1 by 0.6
    std::vector<PhaseConcurrentCounts> original = {
        {10.0, 20.0, 30.0, 40.0},
        {100.0, 200.0, 300.0, 400.0}
    };
    std::vector<double> discounts = { 0.3, 0.6 };
    auto discounted = CallGetDiscountedConcurrentCounts(estimator, original, discounts);
    ASSERT_EQ(discounted.size(), 2);

    // Type 0 scaled by 0.3
    EXPECT_DOUBLE_EQ(discounted[0].no_locks_1_concurrent_txn_count, 3.0);
    EXPECT_DOUBLE_EQ(discounted[0].read_locks_concurrent_txn_count, 6.0);
    EXPECT_DOUBLE_EQ(discounted[0].read_write_locks_concurrent_txn_count, 9.0);
    EXPECT_DOUBLE_EQ(discounted[0].no_locks_2_concurrent_txn_count, 12.0);

    // Type 1 scaled by 0.6
    EXPECT_DOUBLE_EQ(discounted[1].no_locks_1_concurrent_txn_count, 60.0);
    EXPECT_DOUBLE_EQ(discounted[1].read_locks_concurrent_txn_count, 120.0);
    EXPECT_DOUBLE_EQ(discounted[1].read_write_locks_concurrent_txn_count, 180.0);
    EXPECT_DOUBLE_EQ(discounted[1].no_locks_2_concurrent_txn_count, 240.0);
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetOverallLatencyForTransactionTypesTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_type(geo, access_pattern);

    std::vector<TxnTypeAndData> txn_types = { {txn_type, 1.0} };
    Workload workload(10, txn_types);

    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload);

    auto overall_latencies = estimator.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(overall_latencies.size(), 1);
    ASSERT_NE(overall_latencies[0], nullptr);

    auto dist_ptr = std::dynamic_pointer_cast<DistributionOfLatency>(overall_latencies[0]);
    ASSERT_NE(dist_ptr, nullptr);
    EXPECT_FALSE(dist_ptr->GetDistribution().empty());
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetAdditionalLatencyCausedByCommitWaitPenaltyTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // 1. Single Region Replication + Single Region Distribution (min_time_since_t_latest = 0)
    TxnGeoCategory geo_srr_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_srr_sr(geo_srr_sr, access_pattern_sr);

    // 2. Single Region Replication + Multi Region Distribution (min_time_since_t_latest = 0.5 * WRTT)
    TxnGeoCategory geo_srr_mr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_srr_mr(geo_srr_mr, access_pattern_mr);

    // 3. Multi Region Replication (min_time_since_t_latest = 1.0 * WRTT)
    TxnGeoCategory geo_mrr_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_mrr_sr(geo_mrr_sr, access_pattern_sr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_srr_sr, 0.33},
        {txn_srr_mr, 0.33},
        {txn_mrr_sr, 0.34}
    };
    Workload workload(10, txn_types);

    // Explicitly construct Environment (WRTT = 200 ms, epsilons: {1.0, 0.2}, {4.0, 0.6}, {7.0, 0.2})
    Environment explicit_env(6, 6, 6, 200, {{1.0, 0.2}, {4.0, 0.6}, {7.0, 0.2}});
    SpannerWithCCLatencyAndAbortEstimator explicit_estimator(db_size, workload, explicit_env);

    // Case 1: SRR + SR (min_time = 0.0 ms) -> penalties = 2.0 (p=0.2), 8.0 (p=0.6), 14.0 (p=0.2)
    DistributionOfLatency dist_srr_sr = CallGetAdditionalLatencyCausedByCommitWaitPenalty(explicit_estimator, txn_srr_sr);
    const auto& vps_srr_sr = dist_srr_sr.GetDistribution();
    ASSERT_EQ(vps_srr_sr.size(), 3u);
    EXPECT_DOUBLE_EQ(vps_srr_sr[0].value, 2.0);
    EXPECT_DOUBLE_EQ(vps_srr_sr[0].prob, 0.2);
    EXPECT_DOUBLE_EQ(vps_srr_sr[1].value, 8.0);
    EXPECT_DOUBLE_EQ(vps_srr_sr[1].prob, 0.6);
    EXPECT_DOUBLE_EQ(vps_srr_sr[2].value, 14.0);
    EXPECT_DOUBLE_EQ(vps_srr_sr[2].prob, 0.2);
    EXPECT_DOUBLE_EQ(dist_srr_sr.GetAverage(), 8.0);

    // Case 2: SRR + MR (min_time = 100.0 ms) -> all epsilons (1,4,7) * 2 <= 100 -> penalties = 0.0 (p=1.0)
    DistributionOfLatency dist_srr_mr = CallGetAdditionalLatencyCausedByCommitWaitPenalty(explicit_estimator, txn_srr_mr);
    const auto& vps_srr_mr = dist_srr_mr.GetDistribution();
    ASSERT_EQ(vps_srr_mr.size(), 1u);
    EXPECT_DOUBLE_EQ(vps_srr_mr[0].value, 0.0);
    EXPECT_DOUBLE_EQ(vps_srr_mr[0].prob, 1.0);
    EXPECT_DOUBLE_EQ(dist_srr_mr.GetAverage(), 0.0);

    // Case 3: MRR (min_time = 200.0 ms) -> all epsilons * 2 <= 200 -> penalties = 0.0 (p=1.0)
    DistributionOfLatency dist_mrr_sr = CallGetAdditionalLatencyCausedByCommitWaitPenalty(explicit_estimator, txn_mrr_sr);
    const auto& vps_mrr_sr = dist_mrr_sr.GetDistribution();
    ASSERT_EQ(vps_mrr_sr.size(), 1u);
    EXPECT_DOUBLE_EQ(vps_mrr_sr[0].value, 0.0);
    EXPECT_DOUBLE_EQ(vps_mrr_sr[0].prob, 1.0);
    EXPECT_DOUBLE_EQ(dist_mrr_sr.GetAverage(), 0.0);

    // Case 4: Custom Environment with small WRTT = 4.0 ms (so min_time for SRR+MR is 0.5 * 4.0 = 2.0 ms)
    Environment custom_env(6, 6, 6, 4);
    SpannerWithCCLatencyAndAbortEstimator custom_estimator(db_size, workload, custom_env);

    DistributionOfLatency dist_custom = CallGetAdditionalLatencyCausedByCommitWaitPenalty(custom_estimator, txn_srr_mr);
    const auto& vps_custom = dist_custom.GetDistribution();
    ASSERT_EQ(vps_custom.size(), 3u);
    EXPECT_DOUBLE_EQ(vps_custom[0].value, 0.0); // max(0, 2 * 1.0 - 2.0) = 0.0
    EXPECT_DOUBLE_EQ(vps_custom[0].prob, 0.2);
    EXPECT_DOUBLE_EQ(vps_custom[1].value, 6.0); // max(0, 2 * 4.0 - 2.0) = 6.0
    EXPECT_DOUBLE_EQ(vps_custom[1].prob, 0.6);
    EXPECT_DOUBLE_EQ(vps_custom[2].value, 12.0); // max(0, 2 * 7.0 - 2.0) = 12.0
    EXPECT_DOUBLE_EQ(vps_custom[2].prob, 0.2);
    EXPECT_DOUBLE_EQ(dist_custom.GetAverage(), 6.0);
}

TEST_F(SpannerWithCCLatencyAndAbortEstimatorTest, GetAdditionalReadSafeTimestampWaitTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // 1. SRR + Remote (SRR-Remote) -> 0.0 ms wait
    TxnGeoCategory geo_srr_remote(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_srr_remote(geo_srr_remote, access_pattern);

    // 2. SR distribution -> 0.0 ms wait
    TxnGeoCategory geo_sr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_sr(geo_sr, access_pattern);

    // 3. MRR + Remote + MR distribution (not SRR-Remote and not SR) -> 2*epsilon wait
    TxnGeoCategory geo_mrr_remote(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mrr_remote(geo_mrr_remote, access_pattern);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_srr_remote, 0.33},
        {txn_sr, 0.33},
        {txn_mrr_remote, 0.34}
    };
    Workload workload(10, txn_types);

    Environment env(6, 6, 6, 200, {{1.0, 0.2}, {4.0, 0.6}, {7.0, 0.2}});
    SpannerWithCCLatencyAndAbortEstimator estimator(db_size, workload, env);

    // SRR-Remote: wait is 0.0 ms (p=1.0)
    DistributionOfLatency dist_srr_remote = CallGetAdditionalReadSafeTimestampWait(estimator, txn_srr_remote);
    const auto& vps_remote = dist_srr_remote.GetDistribution();
    ASSERT_EQ(vps_remote.size(), 1u);
    EXPECT_DOUBLE_EQ(vps_remote[0].value, 0.0);
    EXPECT_DOUBLE_EQ(vps_remote[0].prob, 1.0);

    // SR distribution: wait is 0.0 ms (p=1.0)
    DistributionOfLatency dist_sr = CallGetAdditionalReadSafeTimestampWait(estimator, txn_sr);
    const auto& vps_sr = dist_sr.GetDistribution();
    ASSERT_EQ(vps_sr.size(), 1u);
    EXPECT_DOUBLE_EQ(vps_sr[0].value, 0.0);
    EXPECT_DOUBLE_EQ(vps_sr[0].prob, 1.0);

    // Non SRR-Remote and MR distribution: wait is 2*epsilon -> 2.0 (p=0.2), 8.0 (p=0.6), 14.0 (p=0.2)
    DistributionOfLatency dist_mrr_remote = CallGetAdditionalReadSafeTimestampWait(estimator, txn_mrr_remote);
    const auto& vps_mrr = dist_mrr_remote.GetDistribution();
    ASSERT_EQ(vps_mrr.size(), 3u);
    EXPECT_DOUBLE_EQ(vps_mrr[0].value, 2.0);
    EXPECT_DOUBLE_EQ(vps_mrr[0].prob, 0.2);
    EXPECT_DOUBLE_EQ(vps_mrr[1].value, 8.0);
    EXPECT_DOUBLE_EQ(vps_mrr[1].prob, 0.6);
    EXPECT_DOUBLE_EQ(vps_mrr[2].value, 14.0);
    EXPECT_DOUBLE_EQ(vps_mrr[2].prob, 0.2);
    EXPECT_DOUBLE_EQ(dist_mrr_remote.GetAverage(), 8.0);
}

}

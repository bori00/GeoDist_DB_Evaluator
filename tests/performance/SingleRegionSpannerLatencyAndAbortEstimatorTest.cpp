#include <gtest/gtest.h>
#include "SingleRegionSpannerLatencyAndAbortEstimator.h"
#include "SpannerWithCCLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>
#include <vector>

namespace performance {

class SingleRegionSpannerLatencyAndAbortEstimatorTest : public ::testing::Test {
protected:
    static Workload CallCreateSingleRegionWorkload(const Workload& workload) {
        return SingleRegionSpannerLatencyAndAbortEstimator::CreateSingleRegionWorkload(workload);
    }
};

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, DelegatesAllCallsToSpannerWithStallTime) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_type_a(geo_a, access_pattern_sr);
    TxnType txn_type_b(geo_b, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.5},
        {txn_type_b, 0.5}
    };
    Workload workload(100, txn_types);
    Environment test_env(10, 12, 14, 200);

    SingleRegionSpannerLatencyAndAbortEstimator single_region_spanner(db_size, workload, test_env);
    SpannerWithCCLatencyAndAbortEstimator spanner_direct(db_size, CallCreateSingleRegionWorkload(workload), test_env);

    auto sr_success = single_region_spanner.GetSuccessLatencyForTransactionTypes();
    auto dir_success = spanner_direct.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(sr_success.size(), dir_success.size());
    double expected_net_delay = (2.0 / 3.0) * test_env.kWRTTMs;
    for (size_t i = 0; i < sr_success.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_success[i]->GetAverage(), dir_success[i]->GetAverage() + expected_net_delay);
    }

    auto sr_abort = single_region_spanner.GetAbortLatencyForTransactionTypes();
    auto dir_abort = spanner_direct.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(sr_abort.size(), dir_abort.size());
    for (size_t i = 0; i < sr_abort.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_abort[i]->GetAverage(), dir_abort[i]->GetAverage() + expected_net_delay);
    }

    auto sr_rates = single_region_spanner.GetAbortRateForTransactionTypes();
    auto dir_rates = spanner_direct.GetAbortRateForTransactionTypes();
    ASSERT_EQ(sr_rates.size(), dir_rates.size());
    for (size_t i = 0; i < sr_rates.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_rates[i]->GetRate(0), dir_rates[i]->GetRate(0));
    }

    auto sr_in_db_success = single_region_spanner.GetSuccessLatenciesInDB();
    ASSERT_EQ(sr_in_db_success.size(), dir_success.size());
    for (size_t i = 0; i < sr_in_db_success.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_in_db_success[i]->GetAverage(), dir_success[i]->GetAverage());
    }

    auto sr_in_db_abort = single_region_spanner.GetAbortLatenciesInDB();
    ASSERT_EQ(sr_in_db_abort.size(), dir_abort.size());
    for (size_t i = 0; i < sr_in_db_abort.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_in_db_abort[i]->GetAverage(), dir_abort[i]->GetAverage());
    }

    auto sr_overall = single_region_spanner.GetOverallLatencyForTransactionTypes();
    auto dir_overall = spanner_direct.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(sr_overall.size(), dir_overall.size());
    for (size_t i = 0; i < sr_overall.size(); ++i) {
        EXPECT_GT(sr_overall[i]->GetAverage(), dir_overall[i]->GetAverage());
    }
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, CreateSingleRegionWorkload) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory orig_geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType orig_txn_type(orig_geo, access_pattern_sr, "orig_sr_txn");

    std::vector<TxnTypeAndData> txn_types = {
        {orig_txn_type, 1.0}
    };
    Workload orig_workload(50, txn_types);

    Workload sr_workload = CallCreateSingleRegionWorkload(orig_workload);

    EXPECT_EQ(sr_workload.kTxnPerSecond, 50);
    ASSERT_EQ(sr_workload.kTxnTypes.size(), 1);

    const auto& new_txn = sr_workload.kTxnTypes[0].kTxnType;
    EXPECT_EQ(new_txn.kName, "orig_sr_txn");
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDistribution.read_value, TxnDataDistribution::SR);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDistribution.write_value, TxnDataDistribution::SR);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kLocality, TransactionLocality::Home);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDataReplication, TransactionDataReplication::MRR);
    EXPECT_EQ(new_txn.kTxnDataAccessPattern, access_pattern_sr);

    std::vector<std::vector<ConflictProbability>> matrix = {{{0.1, 0.1, 0.3}}};
    Workload orig_workload_matrix(50, txn_types, matrix);
    Workload sr_workload_matrix = CallCreateSingleRegionWorkload(orig_workload_matrix);
    ASSERT_TRUE(sr_workload_matrix.kInjectedConflictMatrix.has_value());
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_rw, 0.1);
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_wr, 0.1);
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_ww, 0.3);
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, TotalSuccessAndAbortLatenciesExplicitValuesThreeRegions) {
    // 3 regions, DB size 100 keys
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    // Environment: read=6ms, write=6ms, compute=6ms, WRTT=200ms
    Environment env(6, 6, 6, 200);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType rw_txn(geo, access_pattern_sr, "RW_Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {rw_txn, 1.0}
    };
    // Inject zero conflict matrix (prob_rw=0, prob_wr=0, prob_ww=0) for 0 contention stalls
    std::vector<std::vector<ConflictProbability>> no_conflict_matrix = {{{0.0, 0.0, 0.0}}};
    Workload workload(1, txn_types, no_conflict_matrix);

    SingleRegionSpannerLatencyAndAbortEstimator estimator(db_size, workload, env);

    // 1. Ground Truth In-DB Latencies
    // Spanner MRR, SR, Home: 2PC Consensus = 2.0 * WRTT (400ms) + Read (6ms) + Compute (6ms) + Write (6ms) = 418.0 ms
    const auto& in_db_success = estimator.GetSuccessLatenciesInDB();
    const auto& in_db_abort = estimator.GetAbortLatenciesInDB();
    ASSERT_EQ(in_db_success.size(), 1);
    ASSERT_EQ(in_db_abort.size(), 1);
    EXPECT_DOUBLE_EQ(in_db_success[0]->GetAverage(), 418.0);
    EXPECT_DOUBLE_EQ(in_db_abort[0]->GetAverage(), 418.0);

    const auto& in_db_success_dist = in_db_success[0]->GetDistribution();
    ASSERT_EQ(in_db_success_dist.size(), 1);
    EXPECT_DOUBLE_EQ(in_db_success_dist[0].value, 418.0);
    EXPECT_DOUBLE_EQ(in_db_success_dist[0].prob, 1.0);

    const auto& in_db_abort_dist = in_db_abort[0]->GetDistribution();
    ASSERT_EQ(in_db_abort_dist.size(), 1);
    EXPECT_DOUBLE_EQ(in_db_abort_dist[0].value, 418.0);
    EXPECT_DOUBLE_EQ(in_db_abort_dist[0].prob, 1.0);

    // 2. Ground Truth Client-Perceived Total Success Latency Distribution
    // k = 3 regions -> p_local = 1/3, p_remote = 2/3
    // Local success latency = 418.0 ms (prob 1/3)
    // Remote success latency = 418.0 + 200.0 = 618.0 ms (prob 2/3)
    // Ground Truth Average = (1/3 * 418.0) + (2/3 * 618.0) = 139.33333333333334 + 412.0 = 551.3333333333334 ms (1654.0 / 3.0)
    auto total_success = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(total_success.size(), 1);
    EXPECT_DOUBLE_EQ(total_success[0]->GetAverage(), 1654.0 / 3.0);

    const auto& success_dist = total_success[0]->GetDistribution();
    ASSERT_EQ(success_dist.size(), 2);
    EXPECT_DOUBLE_EQ(success_dist[0].value, 418.0);
    EXPECT_DOUBLE_EQ(success_dist[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(success_dist[1].value, 618.0);
    EXPECT_DOUBLE_EQ(success_dist[1].prob, 2.0 / 3.0);

    auto success_dist_obj = std::dynamic_pointer_cast<DistributionOfLatency>(total_success[0]);
    ASSERT_NE(success_dist_obj, nullptr);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(0.25), 418.0);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(0.50), 618.0);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(0.75), 618.0);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(0.90), 618.0);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(0.99), 618.0);
    EXPECT_DOUBLE_EQ(success_dist_obj->GetPercentile(1.00), 618.0);

    // 3. Ground Truth Client-Perceived Total Abort Latency Distribution
    // Local abort latency = 418.0 ms (prob 1/3)
    // Remote abort latency = 418.0 + 200.0 = 618.0 ms (prob 2/3)
    // Ground Truth Average = (1/3 * 418.0) + (2/3 * 618.0) = 551.3333333333334 ms (1654.0 / 3.0)
    auto total_abort = estimator.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(total_abort.size(), 1);
    EXPECT_DOUBLE_EQ(total_abort[0]->GetAverage(), 1654.0 / 3.0);

    const auto& abort_dist = total_abort[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 418.0);
    EXPECT_DOUBLE_EQ(abort_dist[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(abort_dist[1].value, 618.0);
    EXPECT_DOUBLE_EQ(abort_dist[1].prob, 2.0 / 3.0);

    auto abort_dist_obj = std::dynamic_pointer_cast<DistributionOfLatency>(total_abort[0]);
    ASSERT_NE(abort_dist_obj, nullptr);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(0.25), 418.0);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(0.50), 618.0);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(0.75), 618.0);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(0.90), 618.0);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(0.99), 618.0);
    EXPECT_DOUBLE_EQ(abort_dist_obj->GetPercentile(1.00), 618.0);

    // 4. Ground Truth Overall Latency (0 abort rate -> overall equals success latency)
    auto overall_latencies = estimator.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(overall_latencies.size(), 1);
    EXPECT_NEAR(overall_latencies[0]->GetAverage(), 1654.0 / 3.0, 3.0);
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, TotalSuccessAndAbortLatenciesExplicitValuesSingleRegion) {
    // 1 region -> k = 1 (no client-side network roundtrip added)
    auto db_size = std::make_shared<const GlobalDBSize>(1, 100);
    Environment env(6, 6, 6, 200);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType rw_txn(geo, access_pattern_sr, "RW_Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {rw_txn, 1.0}
    };
    Workload workload(1, txn_types);

    SingleRegionSpannerLatencyAndAbortEstimator estimator(db_size, workload, env);

    const auto& in_db_success = estimator.GetSuccessLatenciesInDB();
    const auto& in_db_abort = estimator.GetAbortLatenciesInDB();
    ASSERT_EQ(in_db_success.size(), 1);
    ASSERT_EQ(in_db_abort.size(), 1);

    auto total_success = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(total_success.size(), 1);
    EXPECT_DOUBLE_EQ(total_success[0]->GetAverage(), in_db_success[0]->GetAverage());

    auto total_abort = estimator.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(total_abort.size(), 1);
    EXPECT_DOUBLE_EQ(total_abort[0]->GetAverage(), in_db_abort[0]->GetAverage());
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, OverallLatencyExplicitGroundTruthWithAborts) {
    // 3 regions, DB size 100 keys
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    Environment env(6, 6, 6, 200);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType rw_txn(geo, access_pattern_sr, "RW_Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {rw_txn, 1.0}
    };

    // Scenario 1: Zero abort rate (P_A = 0.0)
    std::vector<std::vector<ConflictProbability>> zero_conflict_matrix = {{{0.0, 0.0, 0.0}}};
    Workload zero_abort_workload(1, txn_types, zero_conflict_matrix);
    SingleRegionSpannerLatencyAndAbortEstimator zero_abort_estimator(db_size, zero_abort_workload, env);

    auto zero_abort_overall = zero_abort_estimator.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(zero_abort_overall.size(), 1);

    // Local success = 418.0 ms (prob 1/3), Remote success = 618.0 ms (prob 2/3)
    // Expected average = (1/3 * 418) + (2/3 * 618) = 551.3333333333334 ms (1654 / 3)
    EXPECT_NEAR(zero_abort_overall[0]->GetAverage(), 1654.0 / 3.0, 3.0);

    // Verify scenario points in zero-abort overall distribution
    auto zero_abort_dist = zero_abort_overall[0]->GetDistribution();
    ASSERT_GE(zero_abort_dist.size(), 2);
    auto zero_abort_overall_dist = std::dynamic_pointer_cast<DistributionOfLatency>(zero_abort_overall[0]);
    ASSERT_NE(zero_abort_overall_dist, nullptr);
    // 25th percentile falls in local scenario (~418 ms)
    EXPECT_NEAR(zero_abort_overall_dist->GetPercentile(0.25), 418.0, 10.0);
    // 50th percentile and higher fall in remote scenario (~618 ms)
    EXPECT_NEAR(zero_abort_overall_dist->GetPercentile(0.50), 618.0, 10.0);
    EXPECT_NEAR(zero_abort_overall_dist->GetPercentile(0.99), 618.0, 10.0);

    // Scenario 2: 50% conflict matrix
    std::vector<std::vector<ConflictProbability>> matrix_50 = {{{0.5, 0.5, 0.0}}};
    Workload abort_workload_50(1, txn_types, matrix_50);
    SingleRegionSpannerLatencyAndAbortEstimator abort_estimator_50(db_size, abort_workload_50, env);

    auto abort_overall_50 = abort_estimator_50.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(abort_overall_50.size(), 1);

    double p_abort = abort_estimator_50.GetAbortRateForTransactionTypes()[0]->GetRate(0);
    double in_db_success_avg = abort_estimator_50.GetSuccessLatenciesInDB()[0]->GetAverage();
    double in_db_abort_avg = abort_estimator_50.GetAbortLatenciesInDB()[0]->GetAverage();

    // Theoretical expected total runtime with retries
    double local_expected = (in_db_success_avg * (1.0 - p_abort) + in_db_abort_avg * p_abort) / (1.0 - p_abort); // approx for 1-attempt retry
    // Or for full retries series:
    // E[L_local] = in_db_success + (p_abort / (1 - p_abort)) * in_db_abort
    double local_overall_expected = in_db_success_avg + (p_abort / (1.0 - p_abort)) * in_db_abort_avg;
    double remote_overall_expected = (in_db_success_avg + 200.0) + (p_abort / (1.0 - p_abort)) * (in_db_abort_avg + 200.0);

    double expected_overall_avg = (1.0 / 3.0) * local_overall_expected + (2.0 / 3.0) * remote_overall_expected;
    EXPECT_NEAR(abort_overall_50[0]->GetAverage(), expected_overall_avg, 10.0);
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, GetPhaseLatenciesTest) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);
    Environment env(6, 6, 6, 200);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mr_remote(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType rw_txn(geo_mr_remote, access_pattern_sr, "RW_Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {rw_txn, 1.0}
    };
    Workload workload(1, txn_types);

    SingleRegionSpannerLatencyAndAbortEstimator estimator(db_size, workload, env);

    auto phases = estimator.GetPhaseLatencies(rw_txn);
    auto phase_vec = estimator.GetPhaseLatenciesForTxn(rw_txn);

    // Four networking phases plus min_time_since_t_latest in the same trailing slot
    // SpannerNetworkingOnly uses, so both models are read the same way.
    ASSERT_EQ(phase_vec.size(), 5);
    EXPECT_DOUBLE_EQ(phase_vec[0], phases.no_locks_phase_1);
    EXPECT_DOUBLE_EQ(phase_vec[1], phases.only_read_locks);
    EXPECT_DOUBLE_EQ(phase_vec[2], phases.read_write_locks);
    EXPECT_DOUBLE_EQ(phase_vec[3], phases.no_locks_phase_2);
    // Constant 0: a single-region deployment commits locally, so nothing has necessarily
    // elapsed since t_latest was taken.
    EXPECT_DOUBLE_EQ(phase_vec[4], 0.0);

    // Single-region SR Home MRR RW:
    // no_locks_1 = 0 * WRTT + read_time = 6.0
    // only_read_locks = compute_time + 0 * WRTT = 6.0
    // read_write_locks = write_time + 2.0 * WRTT = 6 + 400 = 406.0
    // no_locks_2 = 0 * WRTT = 0.0
    EXPECT_DOUBLE_EQ(phases.no_locks_phase_1, 6.0);
    EXPECT_DOUBLE_EQ(phases.only_read_locks, 6.0);
    EXPECT_DOUBLE_EQ(phases.read_write_locks, 406.0);
    EXPECT_DOUBLE_EQ(phases.no_locks_phase_2, 0.0);
}

} // namespace performance

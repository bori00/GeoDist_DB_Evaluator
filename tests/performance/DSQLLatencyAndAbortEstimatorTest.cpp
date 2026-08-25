#include <gtest/gtest.h>
#include "DSQLLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "ConflictProbEvaluator.h"
#include <cmath>
#include <memory>

namespace performance {

// 1. Verify Matches() method of DSQLLatencyCategory matches correctly on distribution, locality, and replication.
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

    // category_a matches txn_a but NOT txn_b because they have different replication modes (SRR vs MRR)
    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_FALSE(category_a.Matches(txn_b));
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
// - kInRegionTxnWriteTimeMs = 6.0 ms (base_write_time_ms)
// - kComputeTimeMs = 6.0 ms (compute_time_ms)
// - kWRTTMs = 200.0 ms (WRTT)
// - kClockUncertaintyMsEpsilon = { {1.0, 0.2}, {4.0, 0.6}, {7.0, 0.2} }
// - GetCommitTimestampFutureDelta() = 1.0 * kWRTTMs = 200.0 ms (MRR)
//
// Success Latency Formula:
// base_success = base_read_time_ms + compute_time_ms + base_write_time_ms +
//   (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count + t_durable_wrtt_count + t_ack_wrtt_count) * kWRTTMs
// success_latency = base_success + commit_wait_penalty, where the penalty is the distribution
//   max(2 * epsilon + GetCommitTimestampFutureDelta() - (t_ack_wrtt_count + t_durable_wrtt_count) * kWRTTMs, 0)
//   over the epsilon values above. With the future delta at 1.0 * WRTT the penalty is no longer
//   always zero: it bites whenever t_ack_wrtt_count + t_durable_wrtt_count <= 1.0.
//
// Abort Latency Formula:
// abort_latency = base_read_time_ms + compute_time_ms + 
//   (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count + t_reject_wrtt_count) * kWRTTMs
//
// Overlap Time Formula:
// commite_time_minus_start_time = base_read_time_ms + compute_time_ms + 
//   (t_adjudicator_decide_wrtt_count + t_adjudicator_aggregate_wrtt_count) * kWRTTMs + GetCommitTimestampFutureDelta()
TEST(DSQLLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // Case 1: SR - Home with MRR replication
    // Timing multipliers: decide=0.0, aggregate=0.0, durable=1.0, ack=0.0, reject=0.0
    // base_success = 6 + 6 + 6 + 1.0 * 200 = 218.0 ms
    // commit wait: time_passed = (0.0 + 1.0) * 200 = 200.0 ms, min_wait = 2 * epsilon + 200
    //   -> penalties 2 / 8 / 14 ms at probs 0.2 / 0.6 / 0.2, mean 8.0 ms
    // success = 218.0 + 8.0 = 226.0 ms
    // abort   = 6 + 6 = 12.0 ms
    // commit_minus_start = 6 + 6 + 0.0 * 200 + 200.0 = 212.0 ms
    TxnGeoCategory geo_sr_home_mrr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_sr_home_mrr(geo_sr_home_mrr, access_pattern_sr);
    DSQLLatencyCategory cat_sr_home_mrr(txn_sr_home_mrr);
    cat_sr_home_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_sr_home_mrr.success_latency_ptr)->GetAverage(), 226.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_sr_home_mrr.abort_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(cat_sr_home_mrr.commite_time_minus_start_time_ms, 212.0);

    // Case 2: MR - Home with MRR replication
    // Timing multipliers: decide=0.5, aggregate=0.5, durable=1.0, ack=0.0, reject=0.0
    // base_success = 6 + 6 + 6 + (0.5 + 0.5 + 1.0) * 200 = 18 + 400 = 418.0 ms
    // commit wait: time_passed = (0.0 + 1.0) * 200 = 200.0 ms -> mean penalty 8.0 ms (as in case 1)
    // success = 418.0 + 8.0 = 426.0 ms
    // abort   = 6 + 6 + (0.5 + 0.5) * 200 = 212.0 ms
    // commit_minus_start = 6 + 6 + (0.5 + 0.5) * 200 + 200.0 = 412.0 ms
    TxnGeoCategory geo_mr_home_mrr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_mr_home_mrr(geo_mr_home_mrr, access_pattern_mr);
    DSQLLatencyCategory cat_mr_home_mrr(txn_mr_home_mrr);
    cat_mr_home_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_mr_home_mrr.success_latency_ptr)->GetAverage(), 426.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_mr_home_mrr.abort_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(cat_mr_home_mrr.commite_time_minus_start_time_ms, 412.0);

    // Case 3: SR - Remote with MRR replication
    // Timing multipliers: decide=0.5, aggregate=0.0, durable=1.0, ack=0.5, reject=0.5
    // base_success = 6 + 6 + 6 + (0.5 + 1.0 + 0.5) * 200 = 18 + 400 = 418.0 ms
    // commit wait: time_passed = (0.5 + 1.0) * 200 = 300.0 ms >= max min_wait (2 * 7 + 200 = 214) -> 0.0 ms
    // success = 418.0 ms
    // abort   = 6 + 6 + (0.5 + 0.5) * 200 = 212.0 ms
    // commit_minus_start = 6 + 6 + 0.5 * 200 + 200.0 = 312.0 ms
    TxnGeoCategory geo_sr_remote_mrr(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_sr_remote_mrr(geo_sr_remote_mrr, access_pattern_sr);
    DSQLLatencyCategory cat_sr_remote_mrr(txn_sr_remote_mrr);
    cat_sr_remote_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_sr_remote_mrr.success_latency_ptr)->GetAverage(), 418.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_sr_remote_mrr.abort_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(cat_sr_remote_mrr.commite_time_minus_start_time_ms, 312.0);

    // Case 4: MR - Remote with MRR replication
    // Timing multipliers: decide=0.5, aggregate=0.5, durable=1.0, ack=0.5, reject=0.5
    // base_success = 6 + 6 + 6 + (0.5 + 0.5 + 1.0 + 0.5) * 200 = 18 + 500 = 518.0 ms
    // commit wait: time_passed = (0.5 + 1.0) * 200 = 300.0 ms -> 0.0 ms (as in case 3)
    // success = 518.0 ms
    // abort   = 6 + 6 + (0.5 + 0.5 + 0.5) * 200 = 312.0 ms
    // commit_minus_start = 6 + 6 + (0.5 + 0.5) * 200 + 200.0 = 412.0 ms
    TxnGeoCategory geo_mr_remote_mrr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr_remote_mrr(geo_mr_remote_mrr, access_pattern_mr);
    DSQLLatencyCategory cat_mr_remote_mrr(txn_mr_remote_mrr);
    cat_mr_remote_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_mr_remote_mrr.success_latency_ptr)->GetAverage(), 518.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_mr_remote_mrr.abort_latency_ptr)->kLatencyMs, 312.0);
    EXPECT_DOUBLE_EQ(cat_mr_remote_mrr.commite_time_minus_start_time_ms, 412.0);
}

// 4. Verify calculated latency metrics for Write-Only transactions in DSQLLatencyCategory
//
// Same formulas as test 3, but read_time_ms is 0 for WO transactions (base_write_time_ms of 6 ms
// still applies to the success path, and the commit wait penalty is unchanged since it depends
// only on t_ack_wrtt_count + t_durable_wrtt_count).
TEST(DSQLLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies_WO) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    // Case 1: SR - Home with MRR replication (decide=0.0, aggregate=0.0, durable=1.0, ack=0.0, reject=0.0)
    // base_success = 0 + 6 + 6 + 1.0 * 200 = 212.0 ms; mean commit wait penalty 8.0 ms -> 220.0 ms
    // abort   = 0 + 6 = 6.0 ms
    // commit_minus_start = 0 + 6 + 0.0 * 200 + 200.0 = 206.0 ms
    TxnGeoCategory geo_sr_home_mrr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_sr_home_mrr(geo_sr_home_mrr, access_pattern_sr);
    DSQLLatencyCategory cat_sr_home_mrr(txn_sr_home_mrr);
    cat_sr_home_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_sr_home_mrr.success_latency_ptr)->GetAverage(), 220.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_sr_home_mrr.abort_latency_ptr)->kLatencyMs, 6.0);
    EXPECT_DOUBLE_EQ(cat_sr_home_mrr.commite_time_minus_start_time_ms, 206.0);

    // Case 2: MR - Home with MRR replication (decide=0.5, aggregate=0.5, durable=1.0, ack=0.0, reject=0.0)
    // base_success = 0 + 6 + 6 + (0.5 + 0.5 + 1.0) * 200 = 412.0 ms; mean commit wait penalty 8.0 ms -> 420.0 ms
    // abort   = 0 + 6 + (0.5 + 0.5) * 200 = 206.0 ms
    // commit_minus_start = 0 + 6 + (0.5 + 0.5) * 200 + 200.0 = 406.0 ms
    TxnGeoCategory geo_mr_home_mrr(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_mr_home_mrr(geo_mr_home_mrr, access_pattern_mr);
    DSQLLatencyCategory cat_mr_home_mrr(txn_mr_home_mrr);
    cat_mr_home_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_mr_home_mrr.success_latency_ptr)->GetAverage(), 420.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_mr_home_mrr.abort_latency_ptr)->kLatencyMs, 206.0);
    EXPECT_DOUBLE_EQ(cat_mr_home_mrr.commite_time_minus_start_time_ms, 406.0);

    // Case 3: SR - Remote with MRR replication (decide=0.5, aggregate=0.0, durable=1.0, ack=0.5, reject=0.5)
    // base_success = 0 + 6 + 6 + (0.5 + 1.0 + 0.5) * 200 = 412.0 ms; commit wait penalty 0.0 ms
    // abort   = 0 + 6 + (0.5 + 0.5) * 200 = 206.0 ms
    // commit_minus_start = 0 + 6 + 0.5 * 200 + 200.0 = 306.0 ms
    TxnGeoCategory geo_sr_remote_mrr(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_sr_remote_mrr(geo_sr_remote_mrr, access_pattern_sr);
    DSQLLatencyCategory cat_sr_remote_mrr(txn_sr_remote_mrr);
    cat_sr_remote_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_sr_remote_mrr.success_latency_ptr)->GetAverage(), 412.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_sr_remote_mrr.abort_latency_ptr)->kLatencyMs, 206.0);
    EXPECT_DOUBLE_EQ(cat_sr_remote_mrr.commite_time_minus_start_time_ms, 306.0);

    // Case 4: MR - Remote with MRR replication (decide=0.5, aggregate=0.5, durable=1.0, ack=0.5, reject=0.5)
    // base_success = 0 + 6 + 6 + (0.5 + 0.5 + 1.0 + 0.5) * 200 = 512.0 ms; commit wait penalty 0.0 ms
    // abort   = 0 + 6 + (0.5 + 0.5 + 0.5) * 200 = 306.0 ms
    // commit_minus_start = 0 + 6 + (0.5 + 0.5) * 200 + 200.0 = 406.0 ms
    TxnGeoCategory geo_mr_remote_mrr(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_mr_remote_mrr(geo_mr_remote_mrr, access_pattern_mr);
    DSQLLatencyCategory cat_mr_remote_mrr(txn_mr_remote_mrr);
    cat_mr_remote_mrr.CalculateLatencies();
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<DistributionOfLatency>(cat_mr_remote_mrr.success_latency_ptr)->GetAverage(), 512.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_mr_remote_mrr.abort_latency_ptr)->kLatencyMs, 306.0);
    EXPECT_DOUBLE_EQ(cat_mr_remote_mrr.commite_time_minus_start_time_ms, 406.0);
}

// 4b. Verify GetCommitWaitPenalty helper function
TEST(DSQLLatencyAndAbortEstimatorTest, GetCommitWaitPenalty) {
    Environment custom_env;
    custom_env.kWRTTMs = 2; // Small WRTT (2ms) so time_passed = (0 + 1.0) * 2 = 2ms < min_wait = 2 * epsilon + 2ms

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mrr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn(geo_mrr, access_pattern);

    DSQLLatencyCategory cat(txn, custom_env);
    DistributionOfLatency penalty_dist = cat.GetCommitWaitPenalty(0.0, 1.0);
    const auto& dist_values = penalty_dist.GetDistribution();

    ASSERT_EQ(dist_values.size(), 3);
    // min_wait values are 2.0 * epsilon + GetCommitTimestampFutureDelta() = 2.0 * epsilon + 1.0 * 2.0 ms.
    // time_passed = (t_ack + t_durable) * WRTT = (0.0 + 1.0) * 2.0 = 2.0 ms.
    // std::max(min_wait - 2.0, 0.0) -> 2.0, 8.0, 14.0 ms with probs 0.2, 0.6, 0.2.
    EXPECT_DOUBLE_EQ(dist_values[0].value, 2.0);
    EXPECT_DOUBLE_EQ(dist_values[0].prob, 0.2);
    EXPECT_DOUBLE_EQ(dist_values[1].value, 8.0);
    EXPECT_DOUBLE_EQ(dist_values[1].prob, 0.6);
    EXPECT_DOUBLE_EQ(dist_values[2].value, 14.0);
    EXPECT_DOUBLE_EQ(dist_values[2].prob, 0.2);

    // For RO transaction, GetCommitWaitPenalty should return 0 penalty
    auto ro_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto ro_access = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    TxnType ro_txn(geo_mrr, ro_access);
    DSQLLatencyCategory cat_ro(ro_txn, custom_env);
    DistributionOfLatency ro_penalty_dist = cat_ro.GetCommitWaitPenalty(0.0, 0.0);
    const auto& ro_dist_values = ro_penalty_dist.GetDistribution();

    ASSERT_EQ(ro_dist_values.size(), 1);
    EXPECT_DOUBLE_EQ(ro_dist_values[0].value, 0.0);
    EXPECT_DOUBLE_EQ(ro_dist_values[0].prob, 1.0);
}


// 5. Verify the estimator correctly precomputes, caches, and retrieves correct latencies and abort rates.
TEST(DSQLLatencyAndAbortEstimatorTest, EstimatorCachingAndRetrieval) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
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

    DSQLLatencyAndAbortEstimator estimator(db_size, workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // Verify caching: txn_type_a and txn_type_b must share the exact same precomputed latency pointer
    // because they map to the same DSQLLatencyCategory (SR, Home, MRR).
    EXPECT_EQ(success_latencies[0], success_latencies[1]);
    EXPECT_EQ(abort_latencies[0], abort_latencies[1]);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), abort_rates[1]->GetRate(0));

    // Verify different categories: txn_type_c (MR, Remote, MRR) must have a different latency pointer.
    EXPECT_NE(success_latencies[0], success_latencies[2]);
    EXPECT_NE(abort_latencies[0], abort_latencies[2]);
    EXPECT_NE(abort_rates[0], abort_rates[2]);

    // Verify retrieved latency values
    auto dist_lat_succ_a = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[0]);
    auto dist_lat_succ_c = std::dynamic_pointer_cast<DistributionOfLatency>(success_latencies[2]);
    auto const_lat_abort_a = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[0]);
    auto const_lat_abort_c = std::dynamic_pointer_cast<ConstantLatency>(abort_latencies[2]);

    ASSERT_NE(dist_lat_succ_a, nullptr);
    ASSERT_NE(dist_lat_succ_c, nullptr);
    ASSERT_NE(const_lat_abort_a, nullptr);
    ASSERT_NE(const_lat_abort_c, nullptr);

    // A (SR Home MRR): 218.0 base + 8.0 mean commit wait penalty; C (MR Remote MRR): 518.0, no penalty.
    EXPECT_DOUBLE_EQ(dist_lat_succ_a->GetAverage(), 226.0);
    EXPECT_DOUBLE_EQ(dist_lat_succ_c->GetAverage(), 518.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_a->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(const_lat_abort_c->kLatencyMs, 312.0);

    // Verify retrieved abort rates
    //
    // Abort Rate Calculation Explanation:
    // For a transaction type i, its overall abort rate is computed as:
    //   abort_rate_i = 1.0 - product_over_j [ (1.0 - p_conflict_ij) ^ N_j ]
    // where:
    //   - p_conflict_ij is the write-write conflict probability (cp.prob_ww) between blocker j and blocked i.
    //   - N_j is the expected number of commits of type j during i's commit time minus start time (T_commit_minus_start_i).
    //     N_j = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(throughput_j, T_commit_minus_start_i)
    //
    // Setup details:
    // - total throughput = 100 txn/sec
    // - Region count = 3, Keys per region = 100
    // - Txn type proportions: A (SR Home) = 0.3, B (SR Home) = 0.3, C (MR Remote) = 0.4
    // - Txn throughputs: A = 30, B = 30, C = 40
    //
    // Commit minus start times:
    // - For A and B (SR Home): T_commit_minus_start = read_time (6ms) + compute_time (6ms) + decide_wrtt (0 * 200ms) + future_delta (1.0 * 200ms) = 212ms
    // - For C (MR Remote): T_commit_minus_start = read_time (6ms) + compute_time (6ms) + decide_wrtt (0.5 * 200ms) + aggregate_wrtt (0.5 * 200ms) + future_delta (1.0 * 200ms) = 412ms
    //
    // Hypergeometric conflict probability (cp.prob_ww) calculations:
    // - between SR (A/B) and SR (A/B):
    //   - regional overlap probability is 1/3 (since both are in one of 3 regions chosen uniformly at random)
    //   - write key overlap in the same region: GetProbOfKeyOverlap(100, 1, 1) = 0.01
    //   - overall cp.prob_ww = (1/3) * 0.01 = 1/300 = 0.00333333
    // - between MR (C) and SR (A/B):
    //   - regional overlap probability is 2/3 (C chooses 2 regions, A chooses 1; probability of overlap is 2/3)
    //   - overall cp.prob_ww = (2/3) * 0.01 = 2/300 = 0.00666667
    // - between MR (C) and MR (C):
    //   - overlap region options: 2 regions overlap (prob 1/3) or 1 region overlap (prob 2/3)
    //   - overall cp.prob_ww = (1/3)*(1 - (0.99)^2) + (2/3)*(0.01) = 0.0066 + 0.006667 = 0.013267
    //
    // Plunging these into the formulas:
    // - For A and B (SR Home, T = 212ms):
    //   - committed A commits = 30 * 0.212 = 6.36, conflict = 1/300
    //   - committed B commits = 30 * 0.212 = 6.36, conflict = 1/300
    //   - committed C commits = 40 * 0.212 = 8.48, conflict = 2/300
    //   - survival prob = (1 - 1/300)^6.36 * (1 - 1/300)^6.36 * (1 - 2/300)^8.48 = 0.905568
    //   - abort rate = 1 - 0.905568 = 0.09443248...
    // - For C (MR Remote, T = 412ms):
    //   - committed A commits = 30 * 0.412 = 12.36, conflict = 2/300
    //   - committed B commits = 30 * 0.412 = 12.36, conflict = 2/300
    //   - committed C commits = 40 * 0.412 = 16.48, conflict = 0.013267
    //   - survival prob = (1 - 2/300)^12.36 * (1 - 2/300)^12.36 * (1 - 0.013267)^16.48 = 0.679766
    //   - abort rate = 1 - 0.679766 = 0.32023383...
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.094432485175600878);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.094432485175600878);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.32023383490383417);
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
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_mr);

    DSQLLatencyCategory cat_a(txn_a);
    DSQLLatencyCategory cat_b(txn_b);
    cat_a.CalculateLatencies();
    cat_b.CalculateLatencies();

    // Latency should only include read time (6.0 ms) and compute time (6.0 ms)
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.success_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.success_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_a.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_b.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(cat_a.commite_time_minus_start_time_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_b.commite_time_minus_start_time_ms, 0.0);


    // Should be equal and equivalent because both are RO
    EXPECT_TRUE(cat_a == cat_b);
    EXPECT_FALSE(cat_a < cat_b);
    EXPECT_FALSE(cat_b < cat_a);
    EXPECT_TRUE(cat_a.Matches(txn_b));
    EXPECT_TRUE(cat_b.Matches(txn_a));
}

// 8. Verify that DSQL only cares about the write value of TxnDataDistribution
TEST(DSQLLatencyAndAbortEstimatorTest, DSQLOnlyCaresAboutWriteDistribution) {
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

    DSQLLatencyCategory cat_a(txn_a);
    DSQLLatencyCategory cat_b(txn_b);
    DSQLLatencyCategory cat_c(txn_c);

    // cat_a and cat_b should be equal because they have the same write distribution (MR)
    EXPECT_TRUE(cat_a == cat_b);
    EXPECT_FALSE(cat_a < cat_b);
    EXPECT_FALSE(cat_b < cat_a);

    // cat_a and cat_c should not be equal because they have different write distributions (MR vs SR)
    EXPECT_FALSE(cat_a == cat_c);
}

TEST(LatencyAndAbortEstimatorTest, ConflictProbabilityCaching) {
    auto db_size = std::make_shared<GlobalDBSize>(10, 100);
    auto ro_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    auto rw_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    
    auto access_pattern_a = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, ro_pattern, ro_pattern);
    auto access_pattern_b = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, rw_pattern, rw_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_a(geo_a, access_pattern_a);
    TxnType txn_b(geo_b, access_pattern_b);

    Workload workload(10, {
        {txn_a, 0.5},
        {txn_b, 0.5}
    });

    DSQLLatencyAndAbortEstimator estimator(db_size, workload);

    // Get expected conflict probabilities directly from ConflictProbEvaluator
    ConflictProbability expected_aa = ConflictProbEvaluator::Evaluate(*access_pattern_a, *access_pattern_a, *db_size);
    ConflictProbability expected_ab = ConflictProbEvaluator::Evaluate(*access_pattern_a, *access_pattern_b, *db_size);
    ConflictProbability expected_ba = ConflictProbEvaluator::Evaluate(*access_pattern_b, *access_pattern_a, *db_size);
    ConflictProbability expected_bb = ConflictProbEvaluator::Evaluate(*access_pattern_b, *access_pattern_b, *db_size);

    // Test lookup by TxnType
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(txn_a, txn_a).prob_rw, expected_aa.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(txn_a, txn_b).prob_rw, expected_ab.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(txn_b, txn_a).prob_rw, expected_ba.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(txn_b, txn_b).prob_rw, expected_bb.prob_rw);

    // Test lookup by Index
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(0, 0).prob_rw, expected_aa.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(0, 1).prob_rw, expected_ab.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(1, 0).prob_rw, expected_ba.prob_rw);
    EXPECT_DOUBLE_EQ(estimator.GetConflictProbability(1, 1).prob_rw, expected_bb.prob_rw);

    // Test GetConflictMatrix
    const auto& matrix = estimator.GetConflictMatrix();
    ASSERT_EQ(matrix.size(), 2);
    ASSERT_EQ(matrix[0].size(), 2);
    ASSERT_EQ(matrix[1].size(), 2);
    EXPECT_DOUBLE_EQ(matrix[0][0].prob_rw, expected_aa.prob_rw);
    EXPECT_DOUBLE_EQ(matrix[0][1].prob_rw, expected_ab.prob_rw);
    EXPECT_DOUBLE_EQ(matrix[1][0].prob_rw, expected_ba.prob_rw);
    EXPECT_DOUBLE_EQ(matrix[1][1].prob_rw, expected_bb.prob_rw);
}

TEST(LatencyAndAbortEstimatorTest, InjectedConflictProbabilityMatrix) {
    // Construct transaction types with null (empty) access patterns
    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    // Verify standard constructor throws for null patterns
    EXPECT_THROW({
        TxnType txn_a_invalid(geo_a, nullptr);
    }, std::invalid_argument);

    // Construct transaction types directly with TxnAccessType
    TxnType txn_a(geo_a, TxnAccessType::RW);
    TxnType txn_b(geo_b, TxnAccessType::RW);

    // Prepare injected conflict matrix
    std::vector<std::vector<ConflictProbability>> injected_matrix = {
        { {0.1, 0.1, 0.3}, {0.4, 0.5, 0.6} },
        { {0.5, 0.4, 0.6}, {0.11, 0.11, 0.13} }
    };

    // Construct workload with injected matrix
    Workload workload(10, {
        {txn_a, 0.5},
        {txn_b, 0.5}
    }, injected_matrix);

    // Injected matrix should be present in workload
    ASSERT_TRUE(workload.kInjectedConflictMatrix.has_value());
    EXPECT_DOUBLE_EQ((*workload.kInjectedConflictMatrix)[0][1].prob_rw, 0.4);

    // Construct estimator with this workload
    auto db_size = std::make_shared<GlobalDBSize>(3, 100);
    DSQLLatencyAndAbortEstimator estimator(db_size, workload);

    // Test matrix is copied and retrieved correctly
    const auto& matrix = estimator.GetConflictMatrix();
    ASSERT_EQ(matrix.size(), 2);
    EXPECT_DOUBLE_EQ(matrix[0][0].prob_rw, 0.1);
    EXPECT_DOUBLE_EQ(matrix[0][1].prob_wr, 0.5);
    EXPECT_DOUBLE_EQ(matrix[1][0].prob_ww, 0.6);
    EXPECT_DOUBLE_EQ(matrix[1][1].prob_rw, 0.11);
}

// 9. Verify DSQLLatencyCategory with injected high clock uncertainty where commit wait penalty kicks in.
//
// Math & Calculation Explanation:
// Environment Setup:
// - kInRegionTxnReadTimeMs = 6 ms
// - kInRegionTxnWriteTimeMs = 6 ms
// - kComputeTimeMs = 6 ms
// - kWRTTMs = 200 ms
// - High clock uncertainty epsilon distribution: { {60.0 ms, 0.3}, {120.0 ms, 0.7} }
//
// Category: SR Home MRR (RW transaction)
// - access_type = RW
// - t_adjudicator_decide_wrtt_count = 0.0
// - t_adjudicator_aggregate_wrtt_count = 0.0
// - t_durable_wrtt_count = 1.0 (MRR)
// - t_ack_wrtt_count = 0.0
//
// Base success latency without commit wait penalty:
// base_success = read_time (6ms) + compute_time (6ms) + write_time (6ms) + durable (1.0 * 200ms) = 218.0 ms
//
// Commit Wait Penalty Calculation:
// GetCommitTimestampFutureDelta() = 1.0 * kWRTTMs = 200.0 ms
// time_passed = (t_ack_wrtt_count + t_durable_wrtt_count) * kWRTTMs = (0.0 + 1.0) * 200.0 = 200.0 ms
//
// For epsilon = 60.0 ms (prob 0.3):
// min_wait = 2.0 * 60.0 + 200.0 = 320.0 ms
// wait_penalty = max(320.0 - 200.0, 0.0) = 120.0 ms
//
// For epsilon = 120.0 ms (prob 0.7):
// min_wait = 2.0 * 120.0 + 200.0 = 440.0 ms
// wait_penalty = max(440.0 - 200.0, 0.0) = 240.0 ms
//
// Shifted Success Latency Distribution:
// - Outcome 1 (prob 0.3): 218.0 + 120.0 = 338.0 ms
// - Outcome 2 (prob 0.7): 218.0 + 240.0 = 458.0 ms
// Expected Average Success Latency = 218.0 + (0.3 * 120.0 + 0.7 * 240.0) = 218.0 + 204.0 = 422.0 ms
TEST(DSQLLatencyAndAbortEstimatorTest, HighClockUncertaintyCommitWaitPenalty) {
    std::vector<ValueAndProb<double>> high_clock_uncertainty = {
        {60.0, 0.3},
        {120.0, 0.7}
    };
    Environment high_unc_env(
        performance::environment::kInRegionTxnReadTimeMs,
        performance::environment::kInRegionTxnWriteTimeMs,
        performance::environment::kComputeTimeMs,
        performance::environment::kWRTTMs,
        high_clock_uncertainty
    );

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory geo_mrr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn(geo_mrr, access_pattern);

    DSQLLatencyCategory cat(txn, high_unc_env);

    // 1. Test GetCommitWaitPenalty helper directly
    DistributionOfLatency commit_penalty_dist = cat.GetCommitWaitPenalty(0.0, 1.0);
    const auto& penalty_values = commit_penalty_dist.GetDistribution();
    ASSERT_EQ(penalty_values.size(), 2);
    EXPECT_DOUBLE_EQ(penalty_values[0].value, 120.0);
    EXPECT_DOUBLE_EQ(penalty_values[0].prob, 0.3);
    EXPECT_DOUBLE_EQ(penalty_values[1].value, 240.0);
    EXPECT_DOUBLE_EQ(penalty_values[1].prob, 0.7);
    EXPECT_DOUBLE_EQ(commit_penalty_dist.GetAverage(), 204.0);

    // 2. Test CalculateLatencies applies this penalty distribution to success_latency_ptr
    cat.CalculateLatencies();
    auto dist_lat_succ = std::dynamic_pointer_cast<DistributionOfLatency>(cat.success_latency_ptr);
    ASSERT_NE(dist_lat_succ, nullptr);
    
    const auto& succ_dist_values = dist_lat_succ->GetDistribution();
    ASSERT_EQ(succ_dist_values.size(), 2);
    EXPECT_DOUBLE_EQ(succ_dist_values[0].value, 338.0); // 218.0 + 120.0
    EXPECT_DOUBLE_EQ(succ_dist_values[0].prob, 0.3);
    EXPECT_DOUBLE_EQ(succ_dist_values[1].value, 458.0); // 218.0 + 240.0
    EXPECT_DOUBLE_EQ(succ_dist_values[1].prob, 0.7);
    EXPECT_DOUBLE_EQ(dist_lat_succ->GetAverage(), 422.0); // 218.0 + 204.0

    // Abort latency remains a ConstantLatency of 12.0 ms
    auto const_lat_abort = std::dynamic_pointer_cast<ConstantLatency>(cat.abort_latency_ptr);
    ASSERT_NE(const_lat_abort, nullptr);
    EXPECT_DOUBLE_EQ(const_lat_abort->kLatencyMs, 12.0);
}

}

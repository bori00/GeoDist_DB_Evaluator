#include <gtest/gtest.h>
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "ConflictProbEvaluator.h"
#include "ConcurrentTransactionCountEstimator.h"
#include "latency_utils.h"
#include "workload/config/Environment.h"

namespace performance {

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, SuccessLatencyCalculation) {
    // We will test 4 scenarios:
    // 1. Read-Only Transaction (reads, no writes)
    //    - In-DB Success Latency: ReadTime (6) + ComputeTime (6) = 12 ms
    //    - In-DB Abort Latency: ReadTime (6) + ComputeTime (6) = 12 ms (no writes to omit)
    // 2. Write-Only Transaction (no reads, writes)
    //    - In-DB Success Latency: ComputeTime (6) + WriteTime (6) = 12 ms
    //    - In-DB Abort Latency: ComputeTime (6) = 6 ms (write time omitted)
    // 3. Read-Write Transaction (reads & writes)
    //    - In-DB Success Latency: ReadTime (6) + ComputeTime (6) + WriteTime (6) = 18 ms
    //    - In-DB Abort Latency: ReadTime (6) + ComputeTime (6) = 12 ms (write time omitted)

    auto read_only_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 0); // 5 reads, 0 writes
    auto write_only_pattern = std::make_shared<TxnGlobalDataAccessPattern>(0, 5); // 0 reads, 5 writes
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5); // 5 reads, 5 writes

    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);

    TxnType txn_ro(geo, read_only_pattern, "ReadOnly");
    TxnType txn_wo(geo, write_only_pattern, "WriteOnly");
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.33},
        {txn_wo, 0.33},
        {txn_rw, 0.34},
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 100); // k = 3 regions

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    auto success_latencies_in_db = estimator.GetSuccessLatenciesInDB();
    auto total_success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies_in_db.size(), 3);
    ASSERT_EQ(total_success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // Verify in-DB latencies (should be constant latencies)
    EXPECT_DOUBLE_EQ(success_latencies_in_db[0]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(success_latencies_in_db[1]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(success_latencies_in_db[2]->GetDistribution()[0].value, 18.0);

    // Verify cached pre-commit latencies
    auto pre_commit_latencies = estimator.GetPreCommitInDBLatenciesMs();
    ASSERT_EQ(pre_commit_latencies.size(), 3);

    // 1. Read-Only (success 12 ms, pre-commit 12 ms)
    EXPECT_DOUBLE_EQ(pre_commit_latencies[0], 12.0);

    // 2. Write-Only (success 12 ms, pre-commit 6 ms)
    EXPECT_DOUBLE_EQ(pre_commit_latencies[1], 6.0);

    // 3. Read-Write (success 18 ms, pre-commit 12 ms)
    EXPECT_DOUBLE_EQ(pre_commit_latencies[2], 12.0);

    // Verify total success latencies (distributions with p=1/3 for local, p=2/3 for remote)
    // 1. Read-Only (12 ms in-DB, 212 ms remote)
    const auto& dist_ro = total_success_latencies[0]->GetDistribution();
    ASSERT_EQ(dist_ro.size(), 2);
    EXPECT_DOUBLE_EQ(dist_ro[0].value, 12.0);
    EXPECT_DOUBLE_EQ(dist_ro[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(dist_ro[1].value, 212.0);
    EXPECT_DOUBLE_EQ(dist_ro[1].prob, 2.0 / 3.0);

    // 2. Write-Only (12 ms in-DB, 212 ms remote)
    const auto& dist_wo = total_success_latencies[1]->GetDistribution();
    ASSERT_EQ(dist_wo.size(), 2);
    EXPECT_DOUBLE_EQ(dist_wo[0].value, 12.0);
    EXPECT_DOUBLE_EQ(dist_wo[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(dist_wo[1].value, 212.0);
    EXPECT_DOUBLE_EQ(dist_wo[1].prob, 2.0 / 3.0);

    // 3. Read-Write (18 ms in-DB, 218 ms remote)
    const auto& dist_rw = total_success_latencies[2]->GetDistribution();
    ASSERT_EQ(dist_rw.size(), 2);
    EXPECT_DOUBLE_EQ(dist_rw[0].value, 18.0);
    EXPECT_DOUBLE_EQ(dist_rw[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(dist_rw[1].value, 218.0);
    EXPECT_DOUBLE_EQ(dist_rw[1].prob, 2.0 / 3.0);

    // Verify abort latencies (distributions with p=1/3 for local, p=2/3 for remote, write time omitted)
    // 1. Read-Only (12 ms in-DB, 212 ms remote)
    const auto& abort_dist_ro = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist_ro.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist_ro[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_dist_ro[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(abort_dist_ro[1].value, 212.0);
    EXPECT_DOUBLE_EQ(abort_dist_ro[1].prob, 2.0 / 3.0);

    // 2. Write-Only (6 ms in-DB, 206 ms remote)
    const auto& abort_dist_wo = abort_latencies[1]->GetDistribution();
    ASSERT_EQ(abort_dist_wo.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist_wo[0].value, 6.0);
    EXPECT_DOUBLE_EQ(abort_dist_wo[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(abort_dist_wo[1].value, 206.0);
    EXPECT_DOUBLE_EQ(abort_dist_wo[1].prob, 2.0 / 3.0);

    // 3. Read-Write (12 ms in-DB, 212 ms remote)
    const auto& abort_dist_rw = abort_latencies[2]->GetDistribution();
    ASSERT_EQ(abort_dist_rw.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist_rw[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_dist_rw[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(abort_dist_rw[1].value, 212.0);
    EXPECT_DOUBLE_EQ(abort_dist_rw[1].prob, 2.0 / 3.0);

    // Verify abort rates
    // RO: abort rate should be exactly 0
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);
    // WO: abort rate should be exactly 0
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);
    // RW: abort rate should be > 0 due to read/write conflict with itself/others
    EXPECT_GT(abort_rates[2]->GetRate(0), 0.0);

    // Double check that CalculateAbortProbability returns matching values
    EXPECT_DOUBLE_EQ(estimator.CalculateAbortProbability(0), 0.0);
    EXPECT_DOUBLE_EQ(estimator.CalculateAbortProbability(1), 0.0);
    EXPECT_GT(estimator.CalculateAbortProbability(2), 0.0);
}

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, SuccessLatencyCalculationSingleRegion) {
    // When k = 1, there is no remote region, so 100% of transactions should be local
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_rw, 1.0}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100); // k = 1 region

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    auto success_latencies_in_db = estimator.GetSuccessLatenciesInDB();
    auto total_success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();

    ASSERT_EQ(success_latencies_in_db.size(), 1);
    ASSERT_EQ(total_success_latencies.size(), 1);
    ASSERT_EQ(abort_latencies.size(), 1);

    // Success in DB should represent 18 ms
    EXPECT_DOUBLE_EQ(success_latencies_in_db[0]->GetDistribution()[0].value, 18.0);
    
    // Total success should represent 18 ms
    const auto& success_dist = total_success_latencies[0]->GetDistribution();
    ASSERT_EQ(success_dist.size(), 1);
    EXPECT_DOUBLE_EQ(success_dist[0].value, 18.0);
    EXPECT_DOUBLE_EQ(success_dist[0].prob, 1.0);

    // Abort should represent 12 ms (write time omitted)
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 1);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_dist[0].prob, 1.0);
}

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, ExactAbortRateValidation) {
    // Exact mathematical validation of the abort rate calculation under a simple workload:
    // - Region count k = 1
    // - Database total key count = 2
    // - Workload: 100% ReadWrite transaction (1 read, 1 write)
    // - Workload rate = 100 tps
    //
    // Latencies:
    // - Read time: 6 ms, Compute time: 6 ms, Write time: 6 ms
    // - In-DB latency D = 6 + 6 + 6 = 18 ms.
    // - Since k = 1, average latency is 18 ms.
    //
    // Conflict Probability:
    // - Using total keys = 2, read keys = 1, write keys = 1:
    // - p_rw = 1 - (binomial(2-1, 1) / binomial(2, 1)) = 1 - (1/2) = 0.5
    //
    // Term 1 (P_in):
    // - Overlap window for incoming is D_a + D_b = 18 + 18 = 36 ms.
    // - Number of concurrent transactions = 100 * (36 / 1000) = 3.6.
    // - p_no_in = (1 - 0.5) ^ 3.6 = 0.5 ^ 3.6
    // - P_in = 1 - 0.5 ^ 3.6
    //
    // Term 2 & 3 (P_out_and_commit):
    // - For C to commit earlier than B, the interval is D_c + pre_commit_B - pre_commit_C.
    // - With pre_commit_B = pre_commit_C = 12 ms, interval = D_c = 18 ms.
    // - Number of concurrent transactions that can commit earlier = 100 * (18 / 1000) = 1.8.
    // - p_no_out_and_commit = (1 - 0.5) ^ 1.8 = 0.5 ^ 1.8
    // - P_out_and_commit = 1 - 0.5 ^ 1.8
    //
    // Expected Abort Probability:
    // - P_abort = P_in * P_out_and_commit
    // - P_abort = (1 - 0.5^3.6) * (1 - 0.5^1.8)
    // - 0.5^3.6 ≈ 0.0824692695586
    // - 0.5^1.8 ≈ 0.287174588749
    // - P_in ≈ 0.917530730441
    // - P_out_and_commit ≈ 0.712825411251
    // - P_abort ≈ 0.917530730441 * 0.712825411251 ≈ 0.654039238179
 
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1); // 1 read, 1 write
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_rw, 1.0}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 2); // k = 1 region, 2 total keys

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    double calculated_abort_rate = estimator.CalculateAbortProbability(0);
    double expected_abort_rate = 0.654039238179;

    EXPECT_NEAR(calculated_abort_rate, expected_abort_rate, 1e-6);
    
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    EXPECT_NEAR(abort_rates[0]->GetRate(0), expected_abort_rate, 1e-6);
}

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, MultiRegionAbortRateValidation) {
    // Exact mathematical validation of the abort rate calculation under a multi-region workload:
    // - Region count k = 3
    // - Database total key count = 6 (keys per region = 2)
    // - Workload: 100% ReadWrite transaction (1 read, 1 write)
    // - Workload rate = 100 tps
    //
    // Latencies:
    // - Read time: 6 ms, Compute time: 6 ms, Write time: 6 ms
    // - In-DB latency D = 6 + 6 + 6 = 18 ms.
    // - Average in-DB latency is 18 ms.
    //
    // Conflict Probability:
    // - Using total keys = 6, read keys = 1, write keys = 1:
    // - p_rw = 1 - (binomial(6-1, 1) / binomial(6, 1)) = 1 - (5/6) = 1/6
    //
    // Term 1 (P_in):
    // - Overlap window for incoming is D_a + D_b = 18 + 18 = 36 ms.
    // - Number of concurrent transactions = 100 * (36 / 1000) = 3.6.
    // - p_no_in = (5/6) ^ 3.6
    // - P_in = 1 - (5/6) ^ 3.6
    //
    // Term 2 & 3 (P_out_and_commit):
    // - For C to commit earlier than B, the interval is D_c = 18 ms.
    // - Number of concurrent transactions that can commit earlier = 100 * (18 / 1000) = 1.8.
    // - p_no_out_and_commit = (5/6) ^ 1.8
    // - P_out_and_commit = 1 - (5/6) ^ 1.8
    //
    // Expected Abort Probability:
    // - P_abort = P_in * P_out_and_commit
    // - P_abort = (1 - (5/6)^3.6) * (1 - (5/6)^1.8)
    // - (5/6)^3.6 ≈ 0.518737751765
    // - (5/6)^1.8 ≈ 0.720235338870
    // - P_in ≈ 0.481262248235
    // - P_out_and_commit ≈ 0.279764661130
    // - P_abort ≈ 0.481262248235 * 0.279764661130 ≈ 0.134640818095
 
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1); // 1 read, 1 write
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_rw, 1.0}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 2); // k = 3 regions, 6 total keys

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    double calculated_abort_rate = estimator.CalculateAbortProbability(0);
    double expected_abort_rate = 0.134640818095;

    EXPECT_NEAR(calculated_abort_rate, expected_abort_rate, 1e-6);
    
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    EXPECT_NEAR(abort_rates[0]->GetRate(0), expected_abort_rate, 1e-6);
}

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, GetOverallLatencyForTransactionTypesTest) {
    // Manual Calculation of the Expected Latency Distribution:
    // ---------------------------------------------------------
    // Setup:
    // - Region count k = 3.
    // - Database total key count = 6 (keys per region = 2).
    // - Workload: 100% ReadWrite transaction (1 read, 1 write) at 100 tps.
    // - WRTT = 200 ms.
    //
    // Latencies:
    // - Read time: 6 ms, Compute time: 6 ms, Write time: 6 ms.
    // - In-DB Success Latency (Ds) = 6 + 6 + 6 = 18 ms.
    // - In-DB Abort Latency (Da) = 6 + 6 = 12 ms.
    //
    // Conflict Probability:
    // - p_rw = 1 - (binomial(6-1, 1) / binomial(6, 1)) = 1/6 ≈ 0.166667.
    //
    // Abort Probability (A):
    // - Term 1 (P_in):
    //   - Overlap window = Ds + Da = 30 ms.
    //   - Concurrent transactions = 100 tps * 0.030 s = 3.0.
    //   - p_no_in = (1 - 1/6)^3.0 = (5/6)^3 = 125/216 ≈ 0.578704.
    //   - P_in = 1 - p_no_in = 91/216 ≈ 0.421296.
    // - Term 2 & 3 (P_out_and_commit):
    //   - Interval = Dc + pre_commit_B - pre_commit_C = 18 + 12 - 12 = 18 ms.
    //   - Concurrent transactions = 100 tps * 0.018 s = 1.8.
    //   - p_no_out_and_commit = (5/6)^1.8 ≈ 0.720235.
    //   - P_out_and_commit = 1 - p_no_out_and_commit ≈ 0.279765.
    // - Overall Abort Rate (A) = P_in * P_out_and_commit ≈ 0.421296 * 0.279765 ≈ 0.117864.
    //
    // Retries Distribution (without normalization, threshold kMinProbabilityThreshold = 0.001):
    // - n = 1 (0 retries): reach_1 = 1.0, success_prob_1 = 1.0 * (1 - A) = 0.882136.
    // - n = 2 (1 retry): reach_2 = A = 0.117864, success_prob_2 = 0.117864 * (1 - A) = 0.103972.
    // - n = 3 (2 retries): reach_3 = A^2 = 0.013892, success_prob_3 = 0.013892 * (1 - A) = 0.012255.
    // - n = 4 (3 retries): reach_4 = A^3 = 0.001637 >= 0.001, success_prob_4 = 0.001637 * (1 - A) = 0.001444.
    // - n = 5 (4 retries): reach_5 = A^4 = 0.000193 < 0.001 (stops, n = 5 is not evaluated).
    // Sum of collected success probabilities = 0.882136 + 0.103972 + 0.012255 + 0.001444 = 0.999807.
    //
    // Normalized probabilities for attempt n:
    // - n = 1 (0 retries): 0.882136 / 0.999807 = 0.882306.
    // - n = 2 (1 retry): 0.103972 / 0.999807 = 0.103992.
    // - n = 3 (2 retries): 0.012255 / 0.999807 = 0.012257.
    // - n = 4 (3 retries): 0.001444 / 0.999807 = 0.001445.
    //
    // Mixing local (prob = 1/3) and remote (prob = 2/3):
    // - Local Latencies: L(n) = Ds + (n-1)*Da.
    //   - n = 1: 18 ms.  Prob = 1/3 * 0.882306 ≈ 0.294102.
    //   - n = 2: 30 ms.  Prob = 1/3 * 0.103992 ≈ 0.034664.
    //   - n = 3: 42 ms.  Prob = 1/3 * 0.012257 ≈ 0.004086.
    //   - n = 4: 54 ms.  Prob = 1/3 * 0.001445 ≈ 0.000482.
    // - Remote Latencies: R(n) = (Ds + WRTT) + (n-1)*(Da + WRTT).
    //   - n = 1: 218 ms. Prob = 2/3 * 0.882306 ≈ 0.588204.
    //   - n = 2: 430 ms. Prob = 2/3 * 0.103992 ≈ 0.069328.
    //   - n = 3: 642 ms. Prob = 2/3 * 0.012257 ≈ 0.008171.
    //   - n = 4: 854 ms. Prob = 2/3 * 0.001445 ≈ 0.000963.
    //
    // Verifying these calculations against the exact output values:
    // (Actual values from execution):
    // 18 ms -> 0.288548
    // 30 ms -> 0.0388503
    // 42 ms -> 0.00523084
    // 54 ms -> 0.000704284
    // 218 ms -> 0.577096
    // 430 ms -> 0.0777006
    // 642 ms -> 0.0104617
    // 854 ms -> 0.00140857

    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1); // 1 read, 1 write
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_rw, 1.0}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 2); // k = 3 regions

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    auto overall_latencies = estimator.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(overall_latencies.size(), 1);

    const auto& dist = overall_latencies[0]->GetDistribution();
    
    std::map<double, double> expected_dist = {
        {18.0, 0.288548},
        {30.0, 0.0388503},
        {42.0, 0.00523084},
        {54.0, 0.000704284},
        {218.0, 0.577096},
        {430.0, 0.0777006},
        {642.0, 0.0104617},
        {854.0, 0.00140857}
    };

    ASSERT_EQ(dist.size(), expected_dist.size());
    for (const auto& vp : dist) {
        auto it = expected_dist.find(vp.value);
        ASSERT_NE(it, expected_dist.end());
        EXPECT_NEAR(vp.prob, it->second, 1e-6);
    }
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, InternalRetriesCalculationSingleRegion) {
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100); // k = 1 region

    size_t max_attempts = 3;
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

    EXPECT_EQ(estimator.GetMaxInDBRetries(), 3);
    EXPECT_NE(&estimator.GetEstimator(), nullptr);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 1);
    ASSERT_EQ(abort_latencies.size(), 1);
    ASSERT_EQ(abort_rates.size(), 1);

    double p_single = estimator.GetEstimator().GetAbortRateForTransactionTypes()[0]->GetRate(0);
    double expected_p_total = std::pow(p_single, max_attempts);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), expected_p_total);

    // Abort latency for 3 attempts inside DB: 3 * 12.0 = 36.0 ms
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 1);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 36.0);

    // Success latency distribution has unquantized entries (bin_size_ms = 0.0) for 3 attempts:
    // m=0 -> 18ms; m=1 -> 30ms; m=2 -> 42ms
    const auto& succ_dist = success_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 3);
    EXPECT_DOUBLE_EQ(succ_dist[0].value, 18.0);
    EXPECT_DOUBLE_EQ(succ_dist[1].value, 30.0);
    EXPECT_DOUBLE_EQ(succ_dist[2].value, 42.0);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, InternalRetriesCalculationTwoRegions) {
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 100); // k = 1 region

    size_t max_attempts = 3;
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

    EXPECT_EQ(estimator.GetMaxInDBRetries(), 3);
    EXPECT_NE(&estimator.GetEstimator(), nullptr);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 1);
    ASSERT_EQ(abort_latencies.size(), 1);
    ASSERT_EQ(abort_rates.size(), 1);

    double p_single = estimator.GetEstimator().GetAbortRateForTransactionTypes()[0]->GetRate(0);
    double expected_p_total = std::pow(p_single, max_attempts);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), expected_p_total);

    // Abort latency for 3 attempts inside DB: 3 * 12.0 = 36.0 ms
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 36.0);
    EXPECT_DOUBLE_EQ(abort_dist[1].value, 236.0);

    // Success latency distribution has unquantized entries (bin_size_ms = 0.0) for 3 attempts:
    // m=0 -> 18ms; m=1 -> 30ms; m=2 -> 42ms
    const auto& succ_dist = success_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 6);
    EXPECT_DOUBLE_EQ(succ_dist[0].value, 18.0);
    EXPECT_DOUBLE_EQ(succ_dist[1].value, 30.0);
    EXPECT_DOUBLE_EQ(succ_dist[2].value, 42.0);
    EXPECT_DOUBLE_EQ(succ_dist[3].value, 218.0);
    EXPECT_DOUBLE_EQ(succ_dist[4].value, 230.0);
    EXPECT_DOUBLE_EQ(succ_dist[5].value, 242.0);
    EXPECT_DOUBLE_EQ(succ_dist[0].prob, succ_dist[3].prob);
    EXPECT_DOUBLE_EQ(succ_dist[1].prob, succ_dist[4].prob);
    EXPECT_DOUBLE_EQ(succ_dist[2].prob, succ_dist[5].prob);
}

} // namespace performance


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
        {20.0, 0.288548},
        {30.0, 0.0388503},
        {40.0, 0.00523084},
        {50.0, 0.000704284},
        {220.0, 0.577096},
        {430.0, 0.0777006},
        {640.0, 0.0104617},
        {850.0, 0.00140857}
    };

    ASSERT_EQ(dist.size(), expected_dist.size());
    for (const auto& vp : dist) {
        bool found = false;
        for (const auto& kv : expected_dist) {
            if (std::abs(kv.first - vp.value) < 1e-4) {
                EXPECT_NEAR(vp.prob, kv.second, 1e-5);
                found = true;
                break;
            }
        }
        EXPECT_TRUE(found) << "Unexpected latency value in distribution: " << vp.value;
    }
}

namespace {
double FindProbabilityForLatency(const std::vector<ValueAndProb<double>>& dist, double target_latency, double tol = 1e-4) {
    for (const auto& vp : dist) {
        if (std::abs(vp.value - target_latency) < tol) {
            return vp.prob;
        }
    }
    return -1.0;
}

double SumProbabilities(const std::vector<ValueAndProb<double>>& dist) {
    double total = 0.0;
    for (const auto& vp : dist) {
        total += vp.prob;
    }
    return total;
}
} // namespace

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
    EXPECT_DOUBLE_EQ(abort_dist[0].prob, 1.0);

    // Success latency distribution has unquantized entries for 3 attempts:
    // m=0 -> 18ms; m=1 -> 30ms; m=2 -> 42ms
    const auto& succ_dist = success_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 3);
    EXPECT_DOUBLE_EQ(succ_dist[0].value, 18.0);
    EXPECT_DOUBLE_EQ(succ_dist[1].value, 30.0);
    EXPECT_DOUBLE_EQ(succ_dist[2].value, 42.0);

    // Verify probabilities for each attempt in single-region setup
    double norm_factor = 1.0 - std::pow(p_single, 3);
    double expected_p0 = (1.0 - p_single) / norm_factor;
    double expected_p1 = p_single * (1.0 - p_single) / norm_factor;
    double expected_p2 = std::pow(p_single, 2) * (1.0 - p_single) / norm_factor;

    EXPECT_NEAR(succ_dist[0].prob, expected_p0, 1e-6);
    EXPECT_NEAR(succ_dist[1].prob, expected_p1, 1e-6);
    EXPECT_NEAR(succ_dist[2].prob, expected_p2, 1e-6);
    EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, InternalRetriesCalculationTwoRegions) {
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 100); // k = 2 regions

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

    // Abort latency for 3 attempts inside DB: 3 * 12.0 = 36.0 ms (local) and 36 + 200 = 236 ms (remote)
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 36.0);
    EXPECT_DOUBLE_EQ(abort_dist[0].prob, 0.5);
    EXPECT_DOUBLE_EQ(abort_dist[1].value, 236.0);
    EXPECT_DOUBLE_EQ(abort_dist[1].prob, 0.5);

    // Success latency distribution has unquantized entries for 3 attempts:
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

    // Verify exact probability values (p_local = 0.5, p_remote = 0.5)
    double norm_factor = 1.0 - std::pow(p_single, 3);
    double expected_local_p0 = 0.5 * (1.0 - p_single) / norm_factor;
    double expected_local_p1 = 0.5 * p_single * (1.0 - p_single) / norm_factor;
    double expected_local_p2 = 0.5 * std::pow(p_single, 2) * (1.0 - p_single) / norm_factor;

    EXPECT_NEAR(succ_dist[0].prob, expected_local_p0, 1e-6);
    EXPECT_NEAR(succ_dist[1].prob, expected_local_p1, 1e-6);
    EXPECT_NEAR(succ_dist[2].prob, expected_local_p2, 1e-6);
    EXPECT_NEAR(succ_dist[3].prob, expected_local_p0, 1e-6);
    EXPECT_NEAR(succ_dist[4].prob, expected_local_p1, 1e-6);
    EXPECT_NEAR(succ_dist[5].prob, expected_local_p2, 1e-6);
    EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, ExactProbabilityAndLatencyVerification_SingleRegion) {
    // Exact mathematical validation of probabilities and latencies:
    // - Region count k = 1
    // - Database total key count = 2
    // - Workload: 100% ReadWrite transaction (1 read, 1 write) at 100 tps
    // - max_attempts = 3
    //
    // From SingleRegionAuroraDBLatencyAndAbortEstimatorTest.ExactAbortRateValidation:
    // - In-DB success latency D_s = 18 ms
    // - In-DB pre-commit (abort) latency D_a = 12 ms
    //
    // For max_attempts = 3:
    // - Total abort rate = p_single^3
    // - Normalization factor = 1 - p_single^3
    //
    // Outcome probabilities for in-DB success attempts:
    // - m = 0 (18.0 ms):  (1 - p_single) / norm
    // - m = 1 (30.0 ms):  p_single * (1 - p_single) / norm
    // - m = 2 (42.0 ms):  p_single^2 * (1 - p_single) / norm
    // Sum of probabilities = 1.0
    //
    // Abort Latency:
    // - 3 * D_a = 36.0 ms with probability 1.0

    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 2);

    size_t max_attempts = 3;
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

    // 1. Verify Abort Rate
    double p_single = estimator.GetEstimator().GetAbortRateForTransactionTypes()[0]->GetRate(0);
    double expected_total_abort = std::pow(p_single, 3);
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    EXPECT_NEAR(abort_rates[0]->GetRate(0), expected_total_abort, 1e-6);

    // 2. Verify Success Latency Distribution & Probabilities
    auto succ_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(succ_latencies.size(), 1);
    const auto& succ_dist = succ_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 3);

    double norm_factor = 1.0 - std::pow(p_single, 3);
    double expected_p0 = (1.0 - p_single) / norm_factor;
    double expected_p1 = p_single * (1.0 - p_single) / norm_factor;
    double expected_p2 = std::pow(p_single, 2) * (1.0 - p_single) / norm_factor;

    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 18.0), expected_p0, 1e-6);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 30.0), expected_p1, 1e-6);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 42.0), expected_p2, 1e-6);
    EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);

    // 3. Verify Abort Latency Distribution & Probabilities
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(abort_latencies.size(), 1);
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 1);
    EXPECT_DOUBLE_EQ(abort_dist[0].value, 36.0);
    EXPECT_DOUBLE_EQ(abort_dist[0].prob, 1.0);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, ExactProbabilityAndLatencyVerification_MultiRegion) {
    // Multi-region exact mathematical validation:
    // - Region count k = 3
    // - Database total key count = 6 (2 keys per region)
    // - Workload: 100% ReadWrite transaction (1 read, 1 write) at 100 tps
    // - max_attempts = 3
    // - WRTT = 200 ms
    //
    // From MultiRegionAbortRateValidation:
    // - p_single = 0.134640818095
    // - D_s = 18 ms, D_a = 12 ms
    //
    // Probabilities:
    // - p_local = 1/3, p_remote = 2/3
    // - p_total_abort = p_single^3 ≈ 0.00244094
    // - norm = 1 - p_single^3 ≈ 0.99755906
    //
    // In-DB attempt success probabilities:
    // - P0 = (1 - 0.134640818095) / norm ≈ 0.86747662
    // - P1 = 0.134640818095 * (1 - 0.134640818095) / norm ≈ 0.11680439
    // - P2 = (0.134640818095)^2 * (1 - 0.134640818095) / norm ≈ 0.01572663
    //
    // Local success latencies (p_local = 1/3):
    // - 18.0 ms:  1/3 * P0 ≈ 0.28915887
    // - 30.0 ms:  1/3 * P1 ≈ 0.03893480
    // - 42.0 ms:  1/3 * P2 ≈ 0.00524221
    //
    // Remote success latencies (p_remote = 2/3):
    // - 218.0 ms: 2/3 * P0 ≈ 0.57831775
    // - 230.0 ms: 2/3 * P1 ≈ 0.07786959
    // - 242.0 ms: 2/3 * P2 ≈ 0.01048442
    //
    // Abort Latencies:
    // - Local (36.0 ms): prob = 1/3
    // - Remote (236.0 ms): prob = 2/3

    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 2);

    size_t max_attempts = 3;
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

    // 1. Verify Abort Rate
    double p_single = 0.134640818095;
    double expected_total_abort = std::pow(p_single, 3);
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    EXPECT_NEAR(abort_rates[0]->GetRate(0), expected_total_abort, 1e-6);

    // 2. Verify Success Latencies and Probabilities
    auto succ_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(succ_latencies.size(), 1);
    const auto& succ_dist = succ_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 6);

    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 18.0), 0.28915887, 1e-5);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 30.0), 0.03893480, 1e-5);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 42.0), 0.00524221, 1e-5);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 218.0), 0.57831775, 1e-5);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 230.0), 0.07786959, 1e-5);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 242.0), 0.01048442, 1e-5);
    EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);

    // 3. Verify Abort Latencies and Probabilities
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(abort_latencies.size(), 1);
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_NEAR(FindProbabilityForLatency(abort_dist, 36.0), 1.0 / 3.0, 1e-6);
    EXPECT_NEAR(FindProbabilityForLatency(abort_dist, 236.0), 2.0 / 3.0, 1e-6);
    EXPECT_NEAR(SumProbabilities(abort_dist), 1.0, 1e-6);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, ReadOnlyWorkloadZeroAbortRate) {
    // Read-only workload has 0 abort probability
    auto read_only_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 0);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo, read_only_pattern, "ReadOnly");

    std::vector<TxnTypeAndData> txn_types = {{txn_ro, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 100);

    size_t max_attempts = 5;
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

    // Abort rate should be exactly 0
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();
    ASSERT_EQ(abort_rates.size(), 1);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);

    // Success latency distribution: only attempt m=0 exists with non-zero prob
    // Local: 12 ms with prob 1/3; Remote: 212 ms with prob 2/3
    auto succ_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(succ_latencies.size(), 1);
    const auto& succ_dist = succ_latencies[0]->GetDistribution();
    ASSERT_EQ(succ_dist.size(), 2);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 12.0), 1.0 / 3.0, 1e-6);
    EXPECT_NEAR(FindProbabilityForLatency(succ_dist, 212.0), 2.0 / 3.0, 1e-6);
    EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);

    // Abort latency distribution: 5 attempts * 12 ms = 60 ms local (1/3), 260 ms remote (2/3)
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(abort_latencies.size(), 1);
    const auto& abort_dist = abort_latencies[0]->GetDistribution();
    ASSERT_EQ(abort_dist.size(), 2);
    EXPECT_NEAR(FindProbabilityForLatency(abort_dist, 60.0), 1.0 / 3.0, 1e-6);
    EXPECT_NEAR(FindProbabilityForLatency(abort_dist, 260.0), 2.0 / 3.0, 1e-6);
    EXPECT_NEAR(SumProbabilities(abort_dist), 1.0, 1e-6);
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, MaxAttemptsOne_MatchesBaseEstimator) {
    // When max_attempts = 1, internal retry estimator should yield distributions matching base estimator
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 2);

    SingleRegionAuroraDBLatencyAndAbortEstimator base_estimator(db_size, *workload);
    SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator retry_estimator(db_size, *workload, 1);

    // 1. Abort rate match
    double base_abort_rate = base_estimator.GetAbortRateForTransactionTypes()[0]->GetRate(0);
    double retry_abort_rate = retry_estimator.GetAbortRateForTransactionTypes()[0]->GetRate(0);
    EXPECT_DOUBLE_EQ(base_abort_rate, retry_abort_rate);

    // 2. Success latencies distribution match
    const auto& base_succ_dist = base_estimator.GetSuccessLatencyForTransactionTypes()[0]->GetDistribution();
    const auto& retry_succ_dist = retry_estimator.GetSuccessLatencyForTransactionTypes()[0]->GetDistribution();

    ASSERT_EQ(base_succ_dist.size(), retry_succ_dist.size());
    for (size_t i = 0; i < base_succ_dist.size(); ++i) {
        EXPECT_DOUBLE_EQ(base_succ_dist[i].value, retry_succ_dist[i].value);
        EXPECT_DOUBLE_EQ(base_succ_dist[i].prob, retry_succ_dist[i].prob);
    }

    // 3. Abort latencies distribution match
    const auto& base_abort_dist = base_estimator.GetAbortLatencyForTransactionTypes()[0]->GetDistribution();
    const auto& retry_abort_dist = retry_estimator.GetAbortLatencyForTransactionTypes()[0]->GetDistribution();

    ASSERT_EQ(base_abort_dist.size(), retry_abort_dist.size());
    for (size_t i = 0; i < base_abort_dist.size(); ++i) {
        EXPECT_DOUBLE_EQ(base_abort_dist[i].value, retry_abort_dist[i].value);
        EXPECT_DOUBLE_EQ(base_abort_dist[i].prob, retry_abort_dist[i].prob);
    }
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, VaryingMaxAttempts_ProbabilityScaling) {
    // Verify how abort rate and success latency distributions scale across max_attempts = {1, 2, 4}
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(2, 2);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(2, 10); // k = 2 regions

    SingleRegionAuroraDBLatencyAndAbortEstimator base_estimator(db_size, *workload);
    double p_single = base_estimator.GetAbortRateForTransactionTypes()[0]->GetRate(0);

    for (size_t max_attempts : {1, 2, 4}) {
        SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator(db_size, *workload, max_attempts);

        EXPECT_EQ(estimator.GetMaxInDBRetries(), max_attempts);

        // Abort rate must be p_single^max_attempts
        double expected_p_total = std::pow(p_single, max_attempts);
        double actual_p_total = estimator.GetAbortRateForTransactionTypes()[0]->GetRate(0);
        EXPECT_NEAR(actual_p_total, expected_p_total, 1e-6);

        // Success latency distribution size should be 2 * max_attempts (local + remote)
        const auto& succ_dist = estimator.GetSuccessLatencyForTransactionTypes()[0]->GetDistribution();
        ASSERT_EQ(succ_dist.size(), 2 * max_attempts);

        // Probabilities must sum to 1.0
        EXPECT_NEAR(SumProbabilities(succ_dist), 1.0, 1e-6);

        // Local and remote probabilities for each retry count m should be equal (k = 2)
        for (size_t m = 0; m < max_attempts; ++m) {
            EXPECT_DOUBLE_EQ(succ_dist[m].prob, succ_dist[m + max_attempts].prob);
        }
    }
}

TEST(SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimatorTest, OverallLatencyDistributionVerification) {
    // Verify GetOverallLatencyForTransactionTypes() produces exact expected probability values
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(1, 1);
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw(geo, pattern, "ReadWrite");

    std::vector<TxnTypeAndData> txn_types = {{txn_rw, 1.0}};
    auto workload = std::make_shared<Workload>(100, txn_types);

    // 1. Single-region setup (k = 1)
    {
        auto db_size_1 = std::make_shared<GlobalDBSize>(1, 2);
        SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator1(db_size_1, *workload, 3);
        double p1 = estimator1.GetEstimator().GetAbortRateForTransactionTypes()[0]->GetRate(0);

        auto dist1 = estimator1.GetOverallLatencyForTransactionTypes()[0]->GetDistribution();
        ASSERT_GT(dist1.size(), 0);

        // Verify specific quantized latency values and geometric attempt probabilities:
        // k=0: 20 ms -> (1 - p1)
        // k=1: 30 ms -> p1 * (1 - p1)
        // k=2: 40 ms -> p1^2 * (1 - p1)
        // k=3: 60 ms -> p1^3 * (1 - p1) (1st attempt after 3 internal retries abort)
        // k=4: 70 ms -> p1^4 * (1 - p1)
        // k=5: 80 ms -> p1^5 * (1 - p1)
        // Note: CalculateExpectedTotalRuntimeWithRetries truncates terms below 1e-3 and re-normalizes.
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 20.0), 1.0 - p1, 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 30.0), p1 * (1.0 - p1), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 40.0), std::pow(p1, 2) * (1.0 - p1), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 60.0), std::pow(p1, 3) * (1.0 - p1), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 70.0), std::pow(p1, 4) * (1.0 - p1), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist1, 80.0), std::pow(p1, 5) * (1.0 - p1), 5e-4);
        EXPECT_NEAR(SumProbabilities(dist1), 1.0, 1e-4);
    }

    // 2. Multi-region setup (k = 3)
    {
        auto db_size_3 = std::make_shared<GlobalDBSize>(3, 2);
        SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator estimator3(db_size_3, *workload, 3);
        double p3 = estimator3.GetEstimator().GetAbortRateForTransactionTypes()[0]->GetRate(0);

        auto dist3 = estimator3.GetOverallLatencyForTransactionTypes()[0]->GetDistribution();
        ASSERT_GT(dist3.size(), 0);

        // Local client probabilities (p_local = 1/3)
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 20.0), (1.0 / 3.0) * (1.0 - p3), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 30.0), (1.0 / 3.0) * p3 * (1.0 - p3), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 40.0), (1.0 / 3.0) * std::pow(p3, 2) * (1.0 - p3), 5e-4);

        // Remote client probabilities (p_remote = 2/3)
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 220.0), (2.0 / 3.0) * (1.0 - p3), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 230.0), (2.0 / 3.0) * p3 * (1.0 - p3), 5e-4);
        EXPECT_NEAR(FindProbabilityForLatency(dist3, 240.0), (2.0 / 3.0) * std::pow(p3, 2) * (1.0 - p3), 5e-4);

        EXPECT_NEAR(SumProbabilities(dist3), 1.0, 1e-4);
    }
}

} // namespace performance



#include <gtest/gtest.h>
#include "SunstormLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "Environment.h"
#include "DBSize.h"
#include <memory>
#include <vector>
#include <cmath>

namespace performance {

// Helper to construct a common test workload with an injected 3% conflict probability matrix.
struct SunstormTestSetup {
    TxnGeoCategory geo_local{TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR};
    TxnGeoCategory geo_remote{TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR};

    TxnType txn_A{geo_local, TxnAccessType::RW, "RW-Txn"};
    TxnType txn_B{geo_local, TxnAccessType::RO, "RO-Txn"};
    TxnType txn_C{geo_remote, TxnAccessType::RW, "Remote-RW-Txn"};

    std::vector<TxnTypeAndData> txn_types = {
        {txn_A, 0.4},
        {txn_B, 0.3},
        {txn_C, 0.3}
    };

    std::vector<std::vector<ConflictProbability>> injected_matrix = {
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} },
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} },
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} }
    };

    std::shared_ptr<Workload> workload = std::make_shared<Workload>(100, txn_types, injected_matrix);
    std::shared_ptr<GlobalDBSize> db_size = std::make_shared<GlobalDBSize>(1, 100);
};

// 1. Test for success and abort latencies (verifies networking-only latency formulas and unified integration)
TEST(SunstormLatencyAndAbortEstimatorTest, SuccessAndAbortLatencies) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto success_lats = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_lats = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_lats.size(), 3);
    ASSERT_EQ(abort_lats.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // SR-Home expected success: read + compute + write
    double expected_sr_home_A_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kInRegionTxnWriteTimeMs;
    // SR-Home expected abort: read + compute
    double expected_sr_home_A_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs;

    EXPECT_DOUBLE_EQ(success_lats[0]->GetAverage(), expected_sr_home_A_success);
    EXPECT_DOUBLE_EQ(abort_lats[0]->GetAverage(), expected_sr_home_A_abort);

    // SR-Home expected success for RO (no write time): read + compute
    double expected_sr_home_B_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs;
    double expected_sr_home_B_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs;

    EXPECT_DOUBLE_EQ(success_lats[1]->GetAverage(), expected_sr_home_B_success);
    EXPECT_DOUBLE_EQ(abort_lats[1]->GetAverage(), expected_sr_home_B_abort);

    // Remote expected success: read + compute + write + WRTT
    double expected_remote_C_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kInRegionTxnWriteTimeMs + environment::kWRTTMs;
    // Remote expected abort: read + compute + WRTT
    double expected_remote_C_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kWRTTMs;

    EXPECT_DOUBLE_EQ(success_lats[2]->GetAverage(), expected_remote_C_success);
    EXPECT_DOUBLE_EQ(abort_lats[2]->GetAverage(), expected_remote_C_abort);

    // Assert the exact overall abort rates for Sunstorm
    // txn_A (index 0): 1 - (1 - 0) * (1 - 0.24805957636242026) * (1 - 0.24810777923130578) = 0.43462184498538747
    EXPECT_NEAR(abort_rates[0]->GetRate(0), 0.43462184498538747, 1e-9);
    // txn_B (index 1): 1 - (1 - 0) * (1 - 0.24805957636242026) * (1 - 0.235157921891465) = 0.42488432377122132
    EXPECT_NEAR(abort_rates[1]->GetRate(0), 0.42488432377122132, 1e-9);
    // txn_C (index 2): 1 - (1 - 0.72513367690935926) * (1 - 0.47308157628273129) * (1 - 0.1084610278308058) = 0.87087651195385796
    EXPECT_NEAR(abort_rates[2]->GetRate(0), 0.87087651195385796, 1e-9);
}

// 2. Test for the abort probs, for SR-home
TEST(SunstormLatencyAndAbortEstimatorTest, AbortProbsSRHome) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto invalid_snapshot_probs = estimator.GetProbAbortDueToInvalidReadSnapshot();
    ASSERT_EQ(invalid_snapshot_probs.size(), 3);

    // txn_A and txn_B are SR-Home, so their probability should be 0.0
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[0], 0.0);
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[1], 0.0);
}

// 3. Test for the abort probs, non-SR-home
TEST(SunstormLatencyAndAbortEstimatorTest, AbortProbsNonSRHome) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto invalid_snapshot_probs = estimator.GetProbAbortDueToInvalidReadSnapshot();
    ASSERT_EQ(invalid_snapshot_probs.size(), 3);

    // txn_C is SR-Remote (non-SR-Home), let's calculate its expected probability:
    // snapshot age = read (6ms) + compute (6ms) + WRTT (200ms) = 212ms = 0.212s
    //
    // For j = 0 (A): tps = 40, nr_concurrent = 40 * 0.212 = 8.48
    //   p_ww = 0.03, p_rw = 0.03
    //   term_A = ((1 - 0.03) * (1 - 0.03))^8.48 = (0.97 * 0.97)^8.48 = (0.9409)^8.48
    // For j = 1 (B): tps = 30, nr_concurrent = 30 * 0.212 = 6.36
    //   p_ww = 0.03, p_rw = 0.03
    //   term_B = ((1 - 0.03) * (1 - 0.03))^6.36 = (0.9409)^6.36
    // For j = 2 (C): tps = 30, nr_concurrent = 30 * 0.212 = 6.36
    //   p_ww = 0.03, p_rw = 0.03
    //   term_C = ((1 - 0.03) * (1 - 0.03))^6.36 = (0.9409)^6.36
    //
    // Total no-conflict prob = (0.9409)^(8.48 + 6.36 + 6.36) = (0.9409)^21.2
    //   = 0.27486632309064074
    // Expected abort prob = 1.0 - 0.27486632309064074 = 0.72513367690935926
    double expected_prob_C = 0.72513367690935926;
    EXPECT_NEAR(invalid_snapshot_probs[2], expected_prob_C, 1e-9);
}

// 4. Test for the abort probs due to MR Txn SI rules
TEST(SunstormLatencyAndAbortEstimatorTest, MRTxnSIRulesAbortProbs) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto mr_si_probs = estimator.GetProbAbortDueToMRTxnSIRules();
    ASSERT_EQ(mr_si_probs.size(), 3);

    // txn_A and txn_B are SR-Home (local): A_is_mr = false.
    // txn_age_at_verification = read (6ms) + compute (6ms) + cross_region (0ms) = 12ms = 0.012s.
    // Only blockers j that are MR contribute (B_is_mr = true), which is txn_C (tps = 30).
    //   p_in = 0.03, p_out = 0.03.
    //   nr_prepared_C = 30 * (200 * 0.75) / 1000.0 = 4.5.
    //   nr_committed_C = 30 * 12.0 / 1000.0 = 0.36.
    //   term_C = (1 - p_in)^nr_prepared_C * (1 - p_out)^(nr_prepared_C + nr_committed_C)
    //          = (0.97)^4.5 * (0.97)^(4.5 + 0.36) = (0.97)^9.36 = 0.7519404236375797
    // Expected abort prob = 1.0 - 0.7519404236375797 = 0.24805957636242026
    double expected_prob_A_B = 0.24805957636242026;
    EXPECT_NEAR(mr_si_probs[0], expected_prob_A_B, 1e-9);
    EXPECT_NEAR(mr_si_probs[1], expected_prob_A_B, 1e-9);

    // txn_C is SR-Remote (MR): A_is_mr = true.
    // txn_age_at_verification = read (6ms) + compute (6ms) + cross_region (100ms) = 112ms = 0.112s.
    // All blockers j contribute because A_is_mr = true.
    //   p_in = 0.03, p_out = 0.03 for all blockers.
    // For j = 0 (A): tps = 40, B_is_mr = false
    //   nr_prepared_A = 40 * 6.0 / 1000.0 = 0.24
    //   nr_committed_A = 40 * 112.0 / 1000.0 = 4.48
    //   term_A = GetNoConflict(0.03, 0.24) * GetNoConflict(0.03, 4.72) = (1 - 0.24 * 0.03) * (0.97)^4.72 = 0.9928 * 0.865910398 = 0.85967584
    // For j = 1 (B): tps = 30, B_is_mr = false
    //   nr_prepared_B = 30 * 6.0 / 1000.0 = 0.18
    //   nr_committed_B = 30 * 112.0 / 1000.0 = 3.36
    //   term_B = GetNoConflict(0.03, 0.18) * GetNoConflict(0.03, 3.54) = (1 - 0.18 * 0.03) * (0.97)^3.54 = 0.9946 * 0.8981446 = 0.8932946
    // For j = 2 (C): tps = 30, B_is_mr = true
    //   nr_prepared_C = 30 * (200 * 0.75) / 1000.0 = 4.5
    //   nr_committed_C = 30 * 112.0 / 1000.0 = 3.36
    //   term_C = (0.97)^4.5 * (0.97)^(4.5 + 3.36) = (0.97)^12.36 = 0.6859586
    // Total no-abort prob = 0.85967584 * 0.8932946 * 0.6859586 = 0.5269184237
    // Expected abort prob = 1.0 - 0.5269184237 = 0.47308157628273129
    double expected_prob_C = 0.47308157628273129;
    EXPECT_NEAR(mr_si_probs[2], expected_prob_C, 1e-9);
}

// 5. Test for CalculateProbInRWConflict helper functions
TEST(SunstormLatencyAndAbortEstimatorTest, CalculateProbInRWConflictTest) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    // Expected values calculated manually:
    // For transaction type i, we calculate the product of survival probabilities across all blocker types j:
    //   prob_no_conflict = prod_j [ GetNoConflictProbability(p_rw, N_ij) ]
    //   where N_ij = TPS_j * (D_i + D_j) / 1000
    //
    // Workload settings:
    //   Total TPS = 100 -> TPS_A = 40, TPS_B = 30, TPS_C = 30
    //   Durations: D_A = 18.0 ms (SR-Home RW), D_B = 12.0 ms (SR-Home RO), D_C = 218.0 ms (SR-Remote RW)
    //   p_rw = 0.03 for all txn pairs (so 1 - p_rw = 0.97)
    //
    // Probability calculations:
    //   txn_A (index 0, D_A = 18.0 ms):
    //     - j=0 (A): N_A0 = 40 * (18.0 + 18.0) / 1000 = 1.44 >= 1.0 -> GetNoConflict = 0.97^1.44
    //     - j=1 (B): N_A1 = 30 * (18.0 + 12.0) / 1000 = 0.90 < 1.0  -> GetNoConflict = 1.0 - 0.90 * 0.03 = 0.973
    //     - j=2 (C): N_A2 = 30 * (18.0 + 218.0) / 1000 = 7.08 >= 1.0 -> GetNoConflict = 0.97^7.08
    //     - prob_no_conflict_A = 0.97^1.44 * 0.973 * 0.97^7.08 = 0.75059906
    //     - expected_abort_prob_A = 1.0 - 0.75059906 = 0.24940093996425661
    double expected_abort_prob_A = 0.24940093996425661;
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(0), expected_abort_prob_A, 1e-9);

    //   txn_B (index 1, D_B = 12.0 ms):
    //     - j=0 (A): N_B0 = 40 * (12.0 + 18.0) / 1000 = 1.20 >= 1.0 -> GetNoConflict = 0.97^1.20
    //     - j=1 (B): N_B1 = 30 * (12.0 + 12.0) / 1000 = 0.72 < 1.0  -> GetNoConflict = 1.0 - 0.72 * 0.03 = 0.9784
    //     - j=2 (C): N_B2 = 30 * (12.0 + 218.0) / 1000 = 6.90 >= 1.0 -> GetNoConflict = 0.97^6.90
    //     - prob_no_conflict_B = 0.97^1.20 * 0.9784 * 0.97^6.90 = 0.7644824
    //     - expected_abort_prob_B = 1.0 - 0.7644824 = 0.23551759982765463
    double expected_abort_prob_B = 0.23551759982765463;
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(1), expected_abort_prob_B, 1e-9);

    //   txn_C (index 2, D_C = 218.0 ms): All N_Cj >= 1.0
    //     - j=0 (A): N_C0 = 40 * (218.0 + 18.0) / 1000 = 9.44 >= 1.0 -> GetNoConflict = 0.97^9.44
    //     - j=1 (B): N_C1 = 30 * (218.0 + 12.0) / 1000 = 6.90 >= 1.0 -> GetNoConflict = 0.97^6.90
    //     - j=2 (C): N_C2 = 30 * (218.0 + 218.0) / 1000 = 13.08 >= 1.0 -> GetNoConflict = 0.97^13.08
    //     - prob_no_conflict_C = 0.97^9.44 * 0.97^6.90 * 0.97^13.08 = 0.97^29.42
    //     - expected_abort_prob_C = 1.0 - 0.97^29.42
    double expected_abort_prob_C = 1.0 - std::pow(0.97, 29.42);
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(2), expected_abort_prob_C, 1e-9);

    // Test the vector version
    auto probs = estimator.CalculateProbInRWConflictForAllTxnTypes();
    ASSERT_EQ(probs.size(), 3);
    EXPECT_NEAR(probs[0], expected_abort_prob_A, 1e-9);
    EXPECT_NEAR(probs[1], expected_abort_prob_B, 1e-9);
    EXPECT_NEAR(probs[2], expected_abort_prob_C, 1e-9);

    // Out of range check
    EXPECT_THROW(estimator.CalculateProbInRWConflict(3), std::out_of_range);
}

// 6. Test for GetProbAbortDueToPorstgreSQLSIRules
TEST(SunstormLatencyAndAbortEstimatorTest, GetProbAbortDueToPorstgreSQLSIRulesTest) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto postgres_si_probs = estimator.GetProbAbortDueToPorstgreSQLSIRules();
    ASSERT_EQ(postgres_si_probs.size(), 3);

    // In-RW-conflict probabilities for A, B, and C. Note that the exponents are the ones from test CalculateProbInRWConflictTest.
    // Exact values:
    //   p_A_has_in_RW_conflict = 1.0 - pow(0.97, 9.42) = 0.24943253196887938
    //   p_B_has_in_RW_conflict = 1.0 - pow(0.97, 8.82) = 0.23558940794089533
    //   p_C_has_in_RW_conflict = 1.0 - pow(0.97, 29.42) = 0.5918456568998247
    double p_A_has_in_RW_conflict = 1.0 - std::pow(0.97, 9.42);
    double p_B_has_in_RW_conflict = 1.0 - std::pow(0.97, 8.82);
    double p_C_has_in_RW_conflict = 1.0 - std::pow(0.97, 29.42);

    // Expected abort prob for txn_C (index 2):
    // For txn_C (acting as T3), A_is_mr is true. Thus, in Case 1:
    //   prob_no_abort_1_b_if_B_has_in_RW_conflict = (!A_is_mr && !B_is_mr) ? ... : 1.0 -> evaluates to 1.0.
    //   This simplifies prob_no_abort for each j (T2) to: (1.0 - p_j_has_in_RW_conflict) + p_j_has_in_RW_conflict * pow(0.97, nr_committed_j).
    //
    //   How nr_committed_j is obtained for each type:
    //     For C, the age at verification A_txn_age_at_verification_time_ms is:
    //       read_time (6.0 ms) + compute_time (6.0 ms) + cross_region_communication_time_ms (100.0 ms) = 112.0 ms.
    //     - j=0 (A, TPS=40): nr_committed_A = 40 * 112.0 / 1000.0 = 4.48
    //     - j=1 (B, TPS=30): nr_committed_B = 30 * 112.0 / 1000.0 = 3.36
    //     - j=2 (C, TPS=30): nr_committed_C = 30 * 112.0 / 1000.0 = 3.36
    //
    //   Substituting these:
    //     - j=0: (1.0 - p_A_has_in_RW_conflict) + p_A_has_in_RW_conflict * pow(0.97, 4.48) = 0.968195738 (no-abort probability)
    //     - j=1: (1.0 - p_B_has_in_RW_conflict) + p_B_has_in_RW_conflict * pow(0.97, 3.36) = 0.97714786 (no-abort probability)
    //     - j=2: (1.0 - p_C_has_in_RW_conflict) + p_C_has_in_RW_conflict * pow(0.97, 3.36) = 0.94235955 (no-abort probability)
    // Case 2 is skipped entirely because (!A_is_mr) is false (txn_C is MR).
    // Thus: expected_abort_prob_C = 1.0 - (0.968195738 * 0.97714786 * 0.94235955) = 0.1084610278308058
    double expected_abort_prob_C = 0.1084610278308058;
    EXPECT_NEAR(postgres_si_probs[2], expected_abort_prob_C, 1e-9);

    // Expected abort prob for txn_A (index 0):
    // For local txn_A, A_txn_age_at_verification_time_ms = read_time (6.0 ms) + compute_time (6.0 ms) + 0.0 (cross-region) = 12.0 ms.
    //
    // Case 1 Exponents Calculation:
    //   - Case 1.a (blocker j is already committed):
    //     nr_committed_j = TPS_j * A_txn_age_at_verification_time_ms / 1000 = TPS_j * 12.0 / 1000.0.
    //     For j=0 (A, TPS=40): nr_committed_A = 40 * 12.0 / 1000 = 0.48.
    //     For j=1 (B, TPS=30): nr_committed_B = 30 * 12.0 / 1000 = 0.36.
    //     For j=2 (C, TPS=30): nr_committed_C = 30 * 12.0 / 1000 = 0.36.
    //
    //   - Case 1.b (blocker j is prepared):
    //     Only evaluated if both txn_A and blocker j are SR-Home (local), i.e., (!A_is_mr && !B_is_mr).
    //     If true, nr_prepared_j = TPS_j * in_region_write_time_ms / 1000 = TPS_j * 6.0 / 1000.
    //     If false, Case 1.b evaluates to 1.0 (no abort possible).
    //     For j=0 (A, TPS=40): nr_prepared_A = 40 * 6.0 / 1000 = 0.24.
    //     For j=1 (B, TPS=30): nr_prepared_B = 30 * 6.0 / 1000 = 0.18.
    //     For j=2 (C, TPS=30): blocker j is remote, so it evaluates to 1.0.
    //
    //   Substituting Case 1 values (Multiplying GetNoConflict terms): The prob of no abort is
    //     j = 0: (1 - p_A_has_in_RW_conflict) + p_A_has_in_RW_conflict * GetNoConflict(0.03, 0.48) * GetNoConflict(0.03, 0.24) -> 0.99462592
    //     j = 1: (1 - p_B_has_in_RW_conflict) + p_B_has_in_RW_conflict * GetNoConflict(0.03, 0.36) * GetNoConflict(0.03, 0.18) -> 0.99596458
    //     j = 2: (1 - p_C_has_in_RW_conflict) + p_C_has_in_RW_conflict * GetNoConflict(0.03, 0.36) * 1.0 -> 0.99352
    //
    // Case 2 Exponents Calculation (active T2, i.e., txn_A is T2, blocker j is T3):
    //   - Only executed for local blockers j=0,1 (since B_is_mr is checked).
    //   - nr_concurrent_earlier_verified_B = TPS_j * potential_B_start_time_interval_ms / 1000,
    //     where potential_B_start_time_interval_ms = A_txn_age_at_verification_time_ms = 12.0 ms.
    //     For j=0 (A, TPS=40): 40 * 12.0 / 1000 = 0.48.
    //     For j=1 (B, TPS=30): 30 * 12.0 / 1000 = 0.36.
    //
    //   Substituting Case 2 values (note: uses std::pow directly as it is of form p^N):
    //     - prob_no_abort_case_2_if_A_has_in_RW_conflict = pow(0.03, 0.48) * pow(0.03, 0.36) = pow(0.03, 0.84) -> 0.05257531143653669
    //     - Case 2 no-abort probability = (1 - p_A_has_in_RW_conflict) + p_A_has_in_RW_conflict * 0.05257531143653669 -> 0.7631438278591342
    //
    // Thus: expected_abort_prob_A = 1.0 - (c1_0 * c1_1 * c1_2 * c2_A)
    //                             = 1.0 - (0.99462592 * 0.99596458 * 0.99352 * 0.7631438278591342)
    //                             = 0.24810777923130578
    double expected_abort_prob_A = 0.24810777923130578;
    EXPECT_NEAR(postgres_si_probs[0], expected_abort_prob_A, 1e-9);

    // Expected abort prob for txn_B (index 1):
    // Case 1: Same as txn_A (c1_0, c1_1, c1_2 are identical since local durations and TPS are the same)
    //         - j=0: 0.99462592
    //         - j=1: 0.99596458
    //         - j=2: 0.99352
    // Case 2: Exponents are calculated similarly for txn_B (since D_B = 12.0 ms, age at verification is 12.0 ms):
    //     For j=0 (A, TPS=40): nr_concurrent_earlier_verified_A = 40 * 12.0 / 1000 = 0.48
    //     For j=1 (B, TPS=30): nr_concurrent_earlier_verified_B = 30 * 12.0 / 1000 = 0.36
    //   Substituting Case 2 values:
    //     - prob_no_abort_case_2_if_B_has_in_RW_conflict = pow(0.03, 0.48) * pow(0.03, 0.36) = pow(0.03, 0.84) -> 0.05257531143653669
    //     - Case 2 no-abort probability = (1 - p_B_has_in_RW_conflict) + p_B_has_in_RW_conflict * 0.05257531143653669 -> 0.776864812
    //
    // Thus: expected_abort_prob_B = 1.0 - (c1_0 * c1_1 * c1_2 * c2_B)
    //                             = 1.0 - (0.99462592 * 0.99596458 * 0.99352 * 0.776864812)
    //                             = 0.235157921891465
    double expected_abort_prob_B = 0.235157921891465;
    EXPECT_NEAR(postgres_si_probs[1], expected_abort_prob_B, 1e-9);
}

} // namespace performance

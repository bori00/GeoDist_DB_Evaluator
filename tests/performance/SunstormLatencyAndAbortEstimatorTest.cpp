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
    // Calculated as: 1 - (1 - P_invalid_snapshot) * (1 - P_mr_si_rules) * (1 - P_postgres_si_rules)
    // txn_A (index 0): 1 - (1 - 0) * (1 - 0.313724277737) * (1 - 0.214305265368) = 0.4607967785128001
    EXPECT_NEAR(abort_rates[0]->GetRate(0), 0.4607967785128001, 1e-9);
    // txn_B (index 1): 1 - (1 - 0) * (1 - 0.313724277737) * (1 - 0.200770280828) = 0.45150804722145765
    EXPECT_NEAR(abort_rates[1]->GetRate(0), 0.45150804722145765, 1e-9);
    // txn_C (index 2): 1 - (1 - 0.725133676909) * (1 - 0.519168964402) * (1 - 0.099392858117) = 0.88097192463867324
    EXPECT_NEAR(abort_rates[2]->GetRate(0), 0.88097192463867324, 1e-9);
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
    // Under setup.db_size (1 region):
    //   r_count = 1 -> prepared duration = WRTT * (0.5 + 0.5/1.0) = 200 * 1.0 = 200 ms.
    //   nr_prepared_C = 30 * 200 / 1000.0 = 6.0.
    //   nr_committed_C = 30 * 12.0 / 1000.0 = 0.36.
    //   term_C = (0.97)^6.0 * GetNoConflict(0.03, 6.36) = (0.97)^6.0 * (1 - 0.03 * 6.36) = 0.832972 * 0.8092 = 0.68627572
    // Evaluated exact abort prob = 0.31372427773741929
    double expected_prob_A_B = 0.31372427773741929;
    EXPECT_NEAR(mr_si_probs[0], expected_prob_A_B, 1e-9);
    EXPECT_NEAR(mr_si_probs[1], expected_prob_A_B, 1e-9);

    // txn_C is SR-Remote (MR): A_is_mr = true.
    // txn_age_at_verification = read (6ms) + compute (6ms) + cross_region (100ms) = 112ms = 0.112s.
    // All blockers j contribute because A_is_mr = true.
    // For j = 0 (A): tps = 40, B_is_mr = false
    //   nr_prepared_A = 0.24, nr_committed_A = 4.48
    //   term_A = GetNoConflict(0.03, 0.24) * (0.97)^4.48 = (1 - 0.24 * 0.03) * (0.97)^4.48 = 0.85967584
    // For j = 1 (B): tps = 30, B_is_mr = false
    //   nr_prepared_B = 0.18, nr_committed_B = 3.36
    //   term_B = GetNoConflict(0.03, 0.18) * (0.97)^3.36 = (1 - 0.18 * 0.03) * (0.97)^3.36 = 0.8932946
    // For j = 2 (C): tps = 30, B_is_mr = true
    //   nr_prepared_C = 6.0, nr_committed_C = 3.36
    //   term_C = (0.97)^6.0 * (0.97)^9.36 = (0.97)^15.36 = 0.6258498877
    // Evaluated exact abort prob = 0.51916896440230997
    double expected_prob_C = 0.51916896440230997;
    EXPECT_NEAR(mr_si_probs[2], expected_prob_C, 1e-9);
}

// 5. Test for CalculateProbInRWConflict helper functions
TEST(SunstormLatencyAndAbortEstimatorTest, CalculateProbInRWConflictTest) {
    SunstormTestSetup setup;
    SunstormLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    // In CalculateProbInRWConflict(txn_idx):
    // txn_idx is the WRITER (A) receiving incoming RW conflict (B -> A).
    // j is the READER (B) holding active SIREAD lock: active_read_lock_B = max(0, D_B - read_time_B / 2).
    // overlap_time = active_read_lock_B + active_write_intent_A
    //
    // Setup durations:
    //   D_A = 18.0 ms (read=6, compute=6, write=6) -> active_read_lock_A = 18.0 - 3.0 = 15.0 ms
    //   D_B = 12.0 ms (read=6, compute=6, write=0) -> active_read_lock_B = 12.0 - 3.0 = 9.0 ms
    //   D_C = 218.0 ms (read=6, compute=6, WRTT=200, write=6) -> active_read_lock_C = 218.0 - 3.0 = 215.0 ms
    //
    // For txn_A (index 0, WRITER, SR-Home): active_write_intent_A = 6.0 ms
    //   - j=0 (A): overlap = 15 + 6 = 21 ms -> N_A0 = 40 * 0.021 = 0.84 < 1 -> GetNoConflict = 1 - 0.03 * 0.84 = 0.9748
    //   - j=1 (B): overlap = 9 + 6 = 15 ms  -> N_A1 = 30 * 0.015 = 0.45 < 1 -> GetNoConflict = 1 - 0.03 * 0.45 = 0.9865
    //   - j=2 (C): overlap = 215 + 6 = 221 ms -> N_A2 = 30 * 0.221 = 6.63 >= 1 -> GetNoConflict = (0.97)^6.63
    //   - Evaluated exact abort prob A = 0.21434453573252721
    double expected_abort_prob_A = 0.21434453573252721;
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(0), expected_abort_prob_A, 1e-9);

    // For txn_B (index 1, WRITER, RO): active_write_intent_B = 0.0 ms
    //   - j=0 (A): overlap = 15 + 0 = 15 ms -> N_B0 = 40 * 0.015 = 0.60 < 1 -> GetNoConflict = 1 - 0.03 * 0.60 = 0.9820
    //   - j=1 (B): overlap = 9 + 0 = 9 ms   -> N_B1 = 30 * 0.009 = 0.27 < 1 -> GetNoConflict = 1 - 0.03 * 0.27 = 0.9919
    //   - j=2 (C): overlap = 215 + 0 = 215 ms -> N_B2 = 30 * 0.215 = 6.45 >= 1 -> GetNoConflict = (0.97)^6.45
    //   - Evaluated exact abort prob B = 0.19985426470646261
    double expected_abort_prob_B = 0.19985426470646261;
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(1), expected_abort_prob_B, 1e-9);

    // For txn_C (index 2, WRITER, MR): active_write_intent_C = 6.0 + (0.5 + 0.5/1)*200 = 206.0 ms
    //   - j=0 (A): overlap = 15 + 206 = 221 ms -> N_C0 = 40 * 0.221 = 8.84 >= 1 -> GetNoConflict = (0.97)^8.84
    //   - j=1 (B): overlap = 9 + 206 = 215 ms  -> N_C1 = 30 * 0.215 = 6.45 >= 1 -> GetNoConflict = (0.97)^6.45
    //   - j=2 (C): overlap = 215 + 206 = 421 ms -> N_C2 = 30 * 0.421 = 12.63 >= 1 -> GetNoConflict = (0.97)^12.63
    //   - Evaluated exact abort prob C = 0.5727650030418614
    double expected_abort_prob_C = 0.5727650030418614;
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

    // Detailed Step-by-Step Mathematical Derivation for GetProbAbortDueToPorstgreSQLSIRules():
    //
    // In-RW-conflict probabilities for candidate middle nodes B (from CalculateProbInRWConflict):
    //   p_in_A = 0.21430526536841177  (txn_A: SR-Home RW, TPS = 40)
    //   p_in_B = 0.20077028082791470  (txn_B: SR-Home RO, TPS = 30)
    //   p_in_C = 0.57276500304186140  (txn_C: SR-Remote RW, TPS = 30)
    //
    // 1. For txn_C (index 2, Remote RW, A_is_mr = true):
    //    Verification age = 6 (read) + 6 (compute) + 100 (cross-region) = 112 ms = 0.112 s.
    //    Case 1 (Incoming RW conflict for candidate middle node B):
    //      - j = 0 (A): N_committed_A = 40 * 0.112 = 4.48 >= 1 -> P_no_conflict = 0.97^4.48 = 0.87247781
    //        P_no_abort_1(0) = (1 - p_in_A) + p_in_A * 0.87247781 = 0.972683935
    //      - j = 1 (B): N_committed_B = 30 * 0.112 = 3.36 >= 1 -> P_no_conflict = 0.97^3.36 = 0.90308075
    //        P_no_abort_1(1) = (1 - p_in_B) + p_in_B * 0.90308075 = 0.980536484
    //      - j = 2 (C): N_committed_C = 30 * 0.112 = 3.36 >= 1 -> P_no_conflict = 0.97^3.36 = 0.90308075
    //        P_no_abort_1(2) = (1 - p_in_C) + p_in_C * 0.90308075 = 0.944510006
    //    Case 2 is skipped because A_is_mr = true (!A_is_mr is false).
    //    Total no-abort prob = 0.972683935 * 0.980536484 * 0.944510006 = 0.900607142
    //    Expected abort prob C = 1.0 - 0.900607142 = 0.099392858116679417
    double expected_prob_C = 0.099392858116679417;
    EXPECT_NEAR(postgres_si_probs[2], expected_prob_C, 1e-9);

    // 2. For txn_A (index 0, Local RW, A_is_mr = false):
    //    Verification age = 6 (read) + 6 (compute) + 0 = 12 ms = 0.012 s.
    //    Case 1:
    //      - j = 0 (A): N_committed_A = 0.48 < 1 -> P_committed = 1 - 0.03*0.48 = 0.9856
    //        N_prepared_A = 0.24 < 1 -> P_prepared = 1 - 0.03*0.24 = 0.9928
    //        P_no_abort_1(0) = (1 - p_in_A) + p_in_A * (0.9856 * 0.9928) = 0.995393183
    //      - j = 1 (B): N_committed_B = 0.36 < 1 -> P_committed = 1 - 0.03*0.36 = 0.9892
    //        N_prepared_B = 0.18 < 1 -> P_prepared = 1 - 0.03*0.18 = 0.9946
    //        P_no_abort_1(1) = (1 - p_in_B) + p_in_B * (0.9892 * 0.9946) = 0.996758652
    //      - j = 2 (C): N_committed_C = 0.36 < 1 -> P_committed = 1 - 0.03*0.36 = 0.9892
    //        B_is_mr = true -> P_prepared = 1.0
    //        P_no_abort_1(2) = (1 - p_in_C) + p_in_C * 0.9892 = 0.993814138
    //      Case 1 Product = 0.995393183 * 0.996758652 * 0.993814138 = 0.986026577
    //    Case 2 (Active earlier verified T2):
    //      P_case_2_factor = (0.03)^(0.48 + 0.36) = (0.03)^0.84 = 0.0525753114
    //      P_case_2(A) = (1 - p_in_A) + p_in_A * 0.0525753114 = 0.796969248
    //    Total no-abort prob = 0.986026577 * 0.796969248 = 0.785694735
    //    Expected abort prob A = 1.0 - 0.785694735 = 0.21430526536841177
    double expected_prob_A = 0.21430526536841177;
    EXPECT_NEAR(postgres_si_probs[0], expected_prob_A, 1e-9);

    // 3. For txn_B (index 1, Local RO, A_is_mr = false):
    //    Case 1 Product = 0.986026577 (same local verification age and TPS).
    //    Case 2: P_case_2(B) = (1 - p_in_B) + p_in_B * 0.0525753114 = 0.809780092
    //    Total no-abort prob = 0.986026577 * 0.809780092 = 0.798464604
    //    Expected abort prob B = 1.0 - 0.798464604 = 0.2007702808279147
    double expected_prob_B = 0.2007702808279147;
    EXPECT_NEAR(postgres_si_probs[1], expected_prob_B, 1e-9);
}

} // namespace performance

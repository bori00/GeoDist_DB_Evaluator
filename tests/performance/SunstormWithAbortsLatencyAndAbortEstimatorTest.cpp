//
// Created by bori on 7/12/26.
//

#include <gtest/gtest.h>
#include "SunstormWithAbortsLatencyAndAbortEstimator.h"
#include "SunstormNetworkingOnlyLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "Environment.h"
#include "DBSize.h"
#include <memory>
#include <vector>

namespace performance {

// Helper to construct a common test workload with an injected 3% conflict probability matrix.
struct SunstormWithAbortsTestSetup {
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

// 1. Test for success and abort latencies
TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, SuccessAndAbortLatencies) {
    SunstormWithAbortsTestSetup setup;
    SunstormWithAbortsLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);
    SunstormNetworkingOnlyLatencyAndAbortEstimator net_only_estimator(setup.db_size, *setup.workload);

    auto success_lats = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_lats = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    auto net_success_lats = net_only_estimator.GetSuccessLatencyForTransactionTypes();
    auto net_abort_lats = net_only_estimator.GetAbortLatencyForTransactionTypes();
    auto net_abort_rates = net_only_estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_lats.size(), 3);
    ASSERT_EQ(abort_lats.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    for (size_t i = 0; i < 3; ++i) {
        EXPECT_DOUBLE_EQ(success_lats[i]->GetAverage(), net_success_lats[i]->GetAverage());
        EXPECT_DOUBLE_EQ(abort_lats[i]->GetAverage(), net_abort_lats[i]->GetAverage());
        EXPECT_DOUBLE_EQ(abort_rates[i]->GetRate(0), net_abort_rates[i]->GetRate(0));
    }
}

// 2. Test for the abort probs, for SR-home
TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, AbortProbsSRHome) {
    SunstormWithAbortsTestSetup setup;
    SunstormWithAbortsLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    auto invalid_snapshot_probs = estimator.GetProbAbortDueToInvalidReadSnapshot();
    ASSERT_EQ(invalid_snapshot_probs.size(), 3);

    // txn_A and txn_B are SR-Home, so their probability should be 0.0
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[0], 0.0);
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[1], 0.0);
}

// 3. Test for the abort probs, non-SR-home
TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, AbortProbsNonSRHome) {
    SunstormWithAbortsTestSetup setup;
    SunstormWithAbortsLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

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
TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, MRTxnSIRulesAbortProbs) {
    SunstormWithAbortsTestSetup setup;
    SunstormWithAbortsLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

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
    //   term_A = (0.97)^0.24 * (0.97)^(0.24 + 4.48) = (0.97)^4.96
    // For j = 1 (B): tps = 30, B_is_mr = false
    //   nr_prepared_B = 30 * 6.0 / 1000.0 = 0.18
    //   nr_committed_B = 30 * 112.0 / 1000.0 = 3.36
    //   term_B = (0.97)^0.18 * (0.97)^(0.18 + 3.36) = (0.97)^3.72
    // For j = 2 (C): tps = 30, B_is_mr = true
    //   nr_prepared_C = 30 * (200 * 0.75) / 1000.0 = 4.5
    //   nr_committed_C = 30 * 112.0 / 1000.0 = 3.36
    //   term_C = (0.97)^4.5 * (0.97)^(4.5 + 3.36) = (0.97)^12.36
    // Total no-abort prob = (0.97)^(4.96 + 3.72 + 12.36) = (0.97)^21.04 = 0.5268382384465083
    // Expected abort prob = 1.0 - 0.5268382384465083 = 0.47316176155349166
    double expected_prob_C = 0.47316176155349166;
    EXPECT_NEAR(mr_si_probs[2], expected_prob_C, 1e-9);
}

// 5. Test for CalculateProbInRWConflict helper functions
TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, CalculateProbInRWConflictTest) {
    SunstormWithAbortsTestSetup setup;
    SunstormWithAbortsLatencyAndAbortEstimator estimator(setup.db_size, *setup.workload);

    // Expected values calculated manually:
    // txn_A (index 0): 1 - (0.97)^(1.44 + 0.9 + 7.08) = 1 - (0.97)^9.42 = 0.2494893403855117
    double expected_prob_A = 1.0 - std::pow(0.97, 9.42);
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(0), expected_prob_A, 1e-9);

    // txn_B (index 1): 1 - (0.97)^(1.2 + 0.72 + 6.9) = 1 - (0.97)^8.82 = 0.2354934599400974
    double expected_prob_B = 1.0 - std::pow(0.97, 8.82);
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(1), expected_prob_B, 1e-9);

    // txn_C (index 2): 1 - (0.97)^(9.44 + 6.9 + 13.08) = 1 - (0.97)^29.42 = 0.59257888835076515
    double expected_prob_C = 1.0 - std::pow(0.97, 29.42);
    EXPECT_NEAR(estimator.CalculateProbInRWConflict(2), expected_prob_C, 1e-9);

    // Test the vector version
    auto probs = estimator.CalculateProbInRWConflictForAllTxnTypes();
    ASSERT_EQ(probs.size(), 3);
    EXPECT_NEAR(probs[0], expected_prob_A, 1e-9);
    EXPECT_NEAR(probs[1], expected_prob_B, 1e-9);
    EXPECT_NEAR(probs[2], expected_prob_C, 1e-9);

    // Out of range check
    EXPECT_THROW(estimator.CalculateProbInRWConflict(3), std::out_of_range);
}

} // namespace performance

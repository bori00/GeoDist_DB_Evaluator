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

} // namespace performance

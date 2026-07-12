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

TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, BasicCalculations) {
    TxnGeoCategory geo_local(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_remote(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);

    TxnType txn_A(geo_local, TxnAccessType::RW, "RW-Txn");
    TxnType txn_B(geo_local, TxnAccessType::RO, "RO-Txn");
    TxnType txn_C(geo_remote, TxnAccessType::RW, "Remote-RW-Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_A, 0.4},
        {txn_B, 0.3},
        {txn_C, 0.3}
    };

    // Explicitly injected conflict probabilities matrix where all probabilities are 3% (0.03):
    // Rows: blocker [0=A, 1=B, 2=C], Cols: blocked [0=A, 1=B, 2=C]
    // Since all elements are {0.03, 0.03, 0.03}, the symmetry constraints:
    // M[i][j].prob_rw == M[j][i].prob_wr
    // M[i][j].prob_wr == M[j][i].prob_rw
    // M[i][j].prob_ww == M[j][i].prob_ww
    // are trivially satisfied.
    std::vector<std::vector<ConflictProbability>> injected_matrix = {
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} },
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} },
        { {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03}, {0.03, 0.03, 0.03} }
    };

    auto workload = std::make_shared<Workload>(100, txn_types, injected_matrix);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    SunstormWithAbortsLatencyAndAbortEstimator estimator(db_size, *workload);
    SunstormNetworkingOnlyLatencyAndAbortEstimator net_only_estimator(db_size, *workload);

    // Verify success and abort latencies match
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

    // Verify GetProbAbortDueToInvalidReadSnapshot()
    auto invalid_snapshot_probs = estimator.GetProbAbortDueToInvalidReadSnapshot();
    ASSERT_EQ(invalid_snapshot_probs.size(), 3);

    // txn_A and txn_B are SR-Home, so their probability should be 0.0
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[0], 0.0);
    EXPECT_DOUBLE_EQ(invalid_snapshot_probs[1], 0.0);

    // txn_C is SR-Remote, let's calculate its expected probability:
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

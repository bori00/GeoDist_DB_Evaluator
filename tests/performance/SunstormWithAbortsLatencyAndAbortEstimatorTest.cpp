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

namespace performance {

TEST(SunstormWithAbortsLatencyAndAbortEstimatorTest, BasicCalculations) {
    auto pat_A = std::make_shared<TxnGlobalDataAccessPattern>(5, 5);
    auto pat_B = std::make_shared<TxnGlobalDataAccessPattern>(5, 0);

    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);

    TxnType txn_A(geo, pat_A, "RW-Txn");
    TxnType txn_B(geo, pat_B, "RO-Txn");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_A, 0.5},
        {txn_B, 0.5}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    SunstormWithAbortsLatencyAndAbortEstimator estimator(db_size, *workload);
    SunstormNetworkingOnlyLatencyAndAbortEstimator net_only_estimator(db_size, *workload);

    // Verify success, abort latencies, and abort rates match
    auto success_lats = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_lats = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    auto net_success_lats = net_only_estimator.GetSuccessLatencyForTransactionTypes();
    auto net_abort_lats = net_only_estimator.GetAbortLatencyForTransactionTypes();
    auto net_abort_rates = net_only_estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_lats.size(), 2);
    ASSERT_EQ(abort_lats.size(), 2);
    ASSERT_EQ(abort_rates.size(), 2);

    for (size_t i = 0; i < 2; ++i) {
        EXPECT_DOUBLE_EQ(success_lats[i]->GetAverage(), net_success_lats[i]->GetAverage());
        EXPECT_DOUBLE_EQ(abort_lats[i]->GetAverage(), net_abort_lats[i]->GetAverage());
        EXPECT_DOUBLE_EQ(abort_rates[i]->GetRate(0), net_abort_rates[i]->GetRate(0));
        EXPECT_DOUBLE_EQ(abort_rates[i]->GetRate(0), 0.0);
    }
}

} // namespace performance

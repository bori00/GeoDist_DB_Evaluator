#include <gtest/gtest.h>
#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>
#include <vector>

namespace performance {

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, TakeOverNetworkingValues) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);

    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo_local_srr, access_pattern_ro, "RO-Local");
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.5},
        {txn_rw, 0.5}
    };
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    CockroachNetworkingOnlyLatencyAndAbortEstimator net_estimator(db_size, *workload);
    CockroachWithCCLatencyAndAbortEstimator cc_estimator(db_size, *workload);

    auto net_success = net_estimator.GetSuccessLatencyForTransactionTypes();
    auto net_abort = net_estimator.GetAbortLatencyForTransactionTypes();
    auto net_abort_rate = net_estimator.GetAbortRateForTransactionTypes();

    auto cc_success = cc_estimator.GetSuccessLatencyForTransactionTypes();
    auto cc_abort = cc_estimator.GetAbortLatencyForTransactionTypes();
    auto cc_abort_rate = cc_estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(cc_success.size(), 2);
    ASSERT_EQ(cc_abort.size(), 2);
    ASSERT_EQ(cc_abort_rate.size(), 2);

    for (size_t i = 0; i < 2; ++i) {
        EXPECT_DOUBLE_EQ(cc_success[i]->GetAverage(), net_success[i]->GetAverage());
        EXPECT_DOUBLE_EQ(cc_abort[i]->GetAverage(), net_abort[i]->GetAverage());
        EXPECT_DOUBLE_EQ(cc_abort_rate[i]->GetRate(0), net_abort_rate[i]->GetRate(0));
    }
}

TEST(CockroachWithCCLatencyAndAbortEstimatorTest, RelativeHLCErrorPatternsVerification) {
    const auto& patterns = cockroach_config::kRelativeHLCErrorPatterns;
    
    // 5 intervals convolved with 5 intervals => 25 entries
    ASSERT_EQ(patterns.size(), 25);

    double prob_sum = 0.0;
    for (const auto& p : patterns) {
        prob_sum += p.prob_error_in_interval;
    }
    EXPECT_NEAR(prob_sum, 1.0, 1e-9);

    // Verify a specific interval combination:
    // First interval in kHLCErrorPatterns is: {-5.0, 5.0, 0.8}
    // Convolving this with itself:
    // lower = -5.0 - 5.0 = -10.0
    // upper = 5.0 - (-5.0) = 10.0
    // prob = 0.8 * 0.8 = 0.64
    bool found_self_convolution = false;
    for (const auto& p : patterns) {
        if (std::abs(p.error_lower_bound_ms - (-10.0)) < 1e-9 &&
            std::abs(p.error_upper_bound_ms - 10.0) < 1e-9 &&
            std::abs(p.prob_error_in_interval - 0.64) < 1e-9) {
            found_self_convolution = true;
            break;
        }
    }
    EXPECT_TRUE(found_self_convolution);
}

} // namespace performance

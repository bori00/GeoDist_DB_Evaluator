#include <gtest/gtest.h>
#include "SunstormNetworkingOnlyLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include "Environment.h"
#include "DBSize.h"
#include <memory>

namespace performance {

TEST(SunstormNetworkingOnlyLatencyAndAbortEstimatorTest, SuccessLatencyCalculation) {
    // 1. SR-Home (success = read + compute + write, abort = read + compute)
    // 2. Others (success = read + compute + write + WRTT, abort = read + compute + WRTT)
    
    auto pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5); // RW
    
    TxnGeoCategory geo_sr_home(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_mr_home(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_sr_remote(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnGeoCategory geo_mrr_error(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);

    TxnType txn_sr_home(geo_sr_home, pattern, "SR-Home");
    TxnType txn_mr_home(geo_mr_home, pattern, "MR-Home");
    TxnType txn_sr_remote(geo_sr_remote, pattern, "SR-Remote");

    // Check that constructing with MRR throws
    EXPECT_THROW({
        TxnType txn_mrr(geo_mrr_error, pattern, "MRR-Error");
        SunstormNetworkingOnlyLatencyCategory cat(txn_mrr);
    }, std::invalid_argument);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_sr_home, 0.4},
        {txn_mr_home, 0.3},
        {txn_sr_remote, 0.3}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 100000);

    SunstormNetworkingOnlyLatencyAndAbortEstimator estimator(db_size, *workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 3);
    ASSERT_EQ(abort_latencies.size(), 3);
    ASSERT_EQ(abort_rates.size(), 3);

    // SR-Home expected latencies
    double expected_sr_home_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kInRegionTxnWriteTimeMs;
    double expected_sr_home_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs;

    EXPECT_DOUBLE_EQ(success_latencies[0]->GetDistribution()[0].value, expected_sr_home_success);
    EXPECT_DOUBLE_EQ(abort_latencies[0]->GetDistribution()[0].value, expected_sr_home_abort);

    // MR-Home expected latencies
    double expected_mr_home_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kInRegionTxnWriteTimeMs + environment::kWRTTMs;
    double expected_mr_home_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kWRTTMs;

    EXPECT_DOUBLE_EQ(success_latencies[1]->GetDistribution()[0].value, expected_mr_home_success);
    EXPECT_DOUBLE_EQ(abort_latencies[1]->GetDistribution()[0].value, expected_mr_home_abort);

    // SR-Remote expected latencies
    double expected_sr_remote_success = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kInRegionTxnWriteTimeMs + environment::kWRTTMs;
    double expected_sr_remote_abort = environment::kInRegionTxnReadTimeMs + environment::kComputeTimeMs + environment::kWRTTMs;

    EXPECT_DOUBLE_EQ(success_latencies[2]->GetDistribution()[0].value, expected_sr_remote_success);
    EXPECT_DOUBLE_EQ(abort_latencies[2]->GetDistribution()[0].value, expected_sr_remote_abort);

    // Abort rates should be exactly 0
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.0);
}

} // namespace performance

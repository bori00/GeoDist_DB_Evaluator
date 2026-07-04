#include <gtest/gtest.h>
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>

namespace performance {

TEST(SingleRegionAuroraDBLatencyAndAbortEstimatorTest, SuccessLatencyCalculation) {
    // We will test 4 scenarios:
    // 1. Read-Only Transaction (reads, no writes) -> ReadTime (6) + ComputeTime (6) = 12 ms
    // 2. Write-Only Transaction (no reads, writes) -> ComputeTime (6) + WriteTime (6) = 12 ms
    // 3. Read-Write Transaction (reads & writes) -> ReadTime (6) + ComputeTime (6) + WriteTime (6) = 18 ms
    // 4. No-op/Empty Transaction (no reads, no writes) -> ComputeTime (6) = 6 ms

    auto read_only_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 0); // 5 reads, 0 writes
    auto write_only_pattern = std::make_shared<TxnGlobalDataAccessPattern>(0, 5); // 0 reads, 5 writes
    auto read_write_pattern = std::make_shared<TxnGlobalDataAccessPattern>(5, 5); // 5 reads, 5 writes
    auto empty_pattern = std::make_shared<TxnGlobalDataAccessPattern>(0, 0); // 0 reads, 0 writes

    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);

    TxnType txn_ro(geo, read_only_pattern, "ReadOnly");
    TxnType txn_wo(geo, write_only_pattern, "WriteOnly");
    TxnType txn_rw(geo, read_write_pattern, "ReadWrite");
    TxnType txn_empty(geo, empty_pattern, "Empty");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.25},
        {txn_wo, 0.25},
        {txn_rw, 0.25},
        {txn_empty, 0.25}
    };

    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(3, 100);

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    auto success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies.size(), 4);
    ASSERT_EQ(abort_latencies.size(), 4);
    ASSERT_EQ(abort_rates.size(), 4);

    // Read-Only: 12 ms
    EXPECT_DOUBLE_EQ(success_latencies[0]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_latencies[0]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_rates[0]->GetRate(0), 0.0);

    // Write-Only: 12 ms
    EXPECT_DOUBLE_EQ(success_latencies[1]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_latencies[1]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(abort_rates[1]->GetRate(0), 0.0);

    // Read-Write: 18 ms
    EXPECT_DOUBLE_EQ(success_latencies[2]->GetDistribution()[0].value, 18.0);
    EXPECT_DOUBLE_EQ(abort_latencies[2]->GetDistribution()[0].value, 18.0);
    EXPECT_DOUBLE_EQ(abort_rates[2]->GetRate(0), 0.0);

    // Empty: 6 ms
    EXPECT_DOUBLE_EQ(success_latencies[3]->GetDistribution()[0].value, 6.0);
    EXPECT_DOUBLE_EQ(abort_latencies[3]->GetDistribution()[0].value, 6.0);
    EXPECT_DOUBLE_EQ(abort_rates[3]->GetRate(0), 0.0);
}

} // namespace performance

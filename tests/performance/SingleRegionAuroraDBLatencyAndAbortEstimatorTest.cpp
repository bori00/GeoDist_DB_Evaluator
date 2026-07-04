#include <gtest/gtest.h>
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>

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
    // 4. No-op/Empty Transaction (no reads, no writes)
    //    - In-DB Success Latency: ComputeTime (6) = 6 ms
    //    - In-DB Abort Latency: ComputeTime (6) = 6 ms (no writes to omit)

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
    auto db_size = std::make_shared<GlobalDBSize>(3, 100); // k = 3 regions

    SingleRegionAuroraDBLatencyAndAbortEstimator estimator(db_size, *workload);

    auto success_latencies_in_db = estimator.GetSuccessLatenciesInDB();
    auto total_success_latencies = estimator.GetSuccessLatencyForTransactionTypes();
    auto abort_latencies = estimator.GetAbortLatencyForTransactionTypes();
    auto abort_rates = estimator.GetAbortRateForTransactionTypes();

    ASSERT_EQ(success_latencies_in_db.size(), 4);
    ASSERT_EQ(total_success_latencies.size(), 4);
    ASSERT_EQ(abort_latencies.size(), 4);
    ASSERT_EQ(abort_rates.size(), 4);

    // Verify in-DB latencies (should be constant latencies)
    EXPECT_DOUBLE_EQ(success_latencies_in_db[0]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(success_latencies_in_db[1]->GetDistribution()[0].value, 12.0);
    EXPECT_DOUBLE_EQ(success_latencies_in_db[2]->GetDistribution()[0].value, 18.0);
    EXPECT_DOUBLE_EQ(success_latencies_in_db[3]->GetDistribution()[0].value, 6.0);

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

    // 4. Empty (6 ms in-DB, 206 ms remote)
    const auto& dist_empty = total_success_latencies[3]->GetDistribution();
    ASSERT_EQ(dist_empty.size(), 2);
    EXPECT_DOUBLE_EQ(dist_empty[0].value, 6.0);
    EXPECT_DOUBLE_EQ(dist_empty[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(dist_empty[1].value, 206.0);
    EXPECT_DOUBLE_EQ(dist_empty[1].prob, 2.0 / 3.0);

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

    // 4. Empty (6 ms in-DB, 206 ms remote)
    const auto& abort_dist_empty = abort_latencies[3]->GetDistribution();
    ASSERT_EQ(abort_dist_empty.size(), 2);
    EXPECT_DOUBLE_EQ(abort_dist_empty[0].value, 6.0);
    EXPECT_DOUBLE_EQ(abort_dist_empty[0].prob, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(abort_dist_empty[1].value, 206.0);
    EXPECT_DOUBLE_EQ(abort_dist_empty[1].prob, 2.0 / 3.0);

    // Verify abort rates
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_DOUBLE_EQ(abort_rates[i]->GetRate(0), 0.0);
    }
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

} // namespace performance

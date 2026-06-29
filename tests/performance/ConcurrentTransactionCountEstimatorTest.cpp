#include <gtest/gtest.h>
#include "ConcurrentTransactionCountEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>

namespace performance {

TEST(ConcurrentTransactionCountEstimatorTest, GetNrTransactionsDispatchedInTimespan_Basic) {
    // Basic checks: rate (txns/sec) and timespan (ms)
    // 1000 txns/sec for 1000 ms should result in 1000 txns
    EXPECT_DOUBLE_EQ(ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(1000, 1000), 1000.0);

    // 100 txns/sec for 500 ms should result in 50 txns
    EXPECT_DOUBLE_EQ(ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(100, 500), 50.0);

    // 0 txns/sec for 1000 ms should result in 0 txns
    EXPECT_DOUBLE_EQ(ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(0, 1000), 0.0);

    // 500 txns/sec for 1500 ms should result in 750 txns
    EXPECT_DOUBLE_EQ(ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(500, 1500), 750.0);
}

TEST(ConcurrentTransactionCountEstimatorTest, GetNrTransactionsDispatchedInTimespan_Workload) {
    // Create necessary components for Workload
    TxnGeoCategory geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    auto access_pattern = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);

    TxnType txn_type_a(geo, access_pattern);
    TxnType txn_type_b(geo, access_pattern);

    // Workload: 1000 txns/sec
    // 40% Type A, 60% Type B
    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.4},
        {txn_type_b, 0.6}
    };

    Workload workload(1000, txn_types);

    // Estimate for 2000 ms
    // Total transactions: 2000
    // Expected Type A: 0.4 * 1000 * 2000 / 1000 = 800
    // Expected Type B: 0.6 * 1000 * 2000 / 1000 = 1200
    std::vector<double> counts = ConcurrentTransactionCountEstimator::GetNrTransactionsDispatchedInTimespan(workload, 2000);

    ASSERT_EQ(counts.size(), 2);
    EXPECT_DOUBLE_EQ(counts[0], 800.0);
    EXPECT_DOUBLE_EQ(counts[1], 1200.0);
}

}

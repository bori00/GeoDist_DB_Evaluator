#include <gtest/gtest.h>
#include "SingleRegionSpannerLatencyAndAbortEstimator.h"
#include "SpannerWithStallTimeLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <memory>
#include <vector>

namespace performance {

class SingleRegionSpannerLatencyAndAbortEstimatorTest : public ::testing::Test {
protected:
    static Workload CallCreateSingleRegionWorkload(const Workload& workload) {
        return SingleRegionSpannerLatencyAndAbortEstimator::CreateSingleRegionWorkload(workload);
    }
};

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, DelegatesAllCallsToSpannerWithStallTime) {
    auto db_size = std::make_shared<const GlobalDBSize>(3, 100);

    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_b(TxnDataDistribution::MR, TransactionLocality::Remote, TransactionDataReplication::MRR);

    TxnType txn_type_a(geo_a, access_pattern_sr);
    TxnType txn_type_b(geo_b, access_pattern_mr);

    std::vector<TxnTypeAndData> txn_types = {
        {txn_type_a, 0.5},
        {txn_type_b, 0.5}
    };
    Workload workload(100, txn_types);
    Environment test_env(10, 12, 14, 150);

    SingleRegionSpannerLatencyAndAbortEstimator single_region_spanner(db_size, workload, test_env);
    SpannerWithStallTimeLatencyAndAbortEstimator spanner_direct(db_size, CallCreateSingleRegionWorkload(workload), test_env);

    auto sr_success = single_region_spanner.GetSuccessLatencyForTransactionTypes();
    auto dir_success = spanner_direct.GetSuccessLatencyForTransactionTypes();
    ASSERT_EQ(sr_success.size(), dir_success.size());
    for (size_t i = 0; i < sr_success.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_success[i]->GetAverage(), dir_success[i]->GetAverage());
    }

    auto sr_abort = single_region_spanner.GetAbortLatencyForTransactionTypes();
    auto dir_abort = spanner_direct.GetAbortLatencyForTransactionTypes();
    ASSERT_EQ(sr_abort.size(), dir_abort.size());
    for (size_t i = 0; i < sr_abort.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_abort[i]->GetAverage(), dir_abort[i]->GetAverage());
    }

    auto sr_rates = single_region_spanner.GetAbortRateForTransactionTypes();
    auto dir_rates = spanner_direct.GetAbortRateForTransactionTypes();
    ASSERT_EQ(sr_rates.size(), dir_rates.size());
    for (size_t i = 0; i < sr_rates.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_rates[i]->GetRate(0), dir_rates[i]->GetRate(0));
    }

    auto sr_overall = single_region_spanner.GetOverallLatencyForTransactionTypes();
    auto dir_overall = spanner_direct.GetOverallLatencyForTransactionTypes();
    ASSERT_EQ(sr_overall.size(), dir_overall.size());
    for (size_t i = 0; i < sr_overall.size(); ++i) {
        EXPECT_DOUBLE_EQ(sr_overall[i]->GetAverage(), dir_overall[i]->GetAverage());
    }
}

TEST_F(SingleRegionSpannerLatencyAndAbortEstimatorTest, CreateSingleRegionWorkload) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    TxnGeoCategory orig_geo(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType orig_txn_type(orig_geo, access_pattern_sr, "orig_sr_txn");

    std::vector<TxnTypeAndData> txn_types = {
        {orig_txn_type, 1.0}
    };
    Workload orig_workload(50, txn_types);

    Workload sr_workload = CallCreateSingleRegionWorkload(orig_workload);

    EXPECT_EQ(sr_workload.kTxnPerSecond, 50);
    ASSERT_EQ(sr_workload.kTxnTypes.size(), 1);

    const auto& new_txn = sr_workload.kTxnTypes[0].kTxnType;
    EXPECT_EQ(new_txn.kName, "orig_sr_txn");
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDistribution.read_value, TxnDataDistribution::SR);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDistribution.write_value, TxnDataDistribution::SR);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kLocality, TransactionLocality::Home);
    EXPECT_EQ(new_txn.kTxnGeoCategory.kDataReplication, TransactionDataReplication::MRR);
    EXPECT_EQ(new_txn.kTxnDataAccessPattern, access_pattern_sr);

    std::vector<std::vector<ConflictProbability>> matrix = {{{0.1, 0.1, 0.3}}};
    Workload orig_workload_matrix(50, txn_types, matrix);
    Workload sr_workload_matrix = CallCreateSingleRegionWorkload(orig_workload_matrix);
    ASSERT_TRUE(sr_workload_matrix.kInjectedConflictMatrix.has_value());
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_rw, 0.1);
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_wr, 0.1);
    EXPECT_DOUBLE_EQ((*sr_workload_matrix.kInjectedConflictMatrix)[0][0].prob_ww, 0.3);
}

} // namespace performance

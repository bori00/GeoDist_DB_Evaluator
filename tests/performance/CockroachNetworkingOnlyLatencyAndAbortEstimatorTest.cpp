#include <gtest/gtest.h>
#include "CockroachNetworkingOnlyLatencyAndAbortEstimator.h"
#include "Workload.h"
#include "TxnType.h"
#include <cmath>
#include <memory>

namespace performance {

// 1. Verify Matches() method of CockroachNetworkingOnlyLatencyCategory matches correctly
TEST(CockroachNetworkingOnlyLatencyAndAbortEstimatorTest, CategoryMatching) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto access_pattern_sr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern, reg_pattern);
    auto access_pattern_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern, reg_pattern);

    TxnGeoCategory geo_a(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_b(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnGeoCategory geo_c(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnGeoCategory geo_d(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnGeoCategory geo_e(TxnDataDistribution::MR, TransactionLocality::Home, TransactionDataReplication::MRR);

    TxnType txn_a(geo_a, access_pattern_sr);
    TxnType txn_b(geo_b, access_pattern_sr);
    TxnType txn_c(geo_c, access_pattern_sr);
    TxnType txn_d(geo_d, access_pattern_mr);
    TxnType txn_e(geo_e, access_pattern_mr);

    CockroachNetworkingOnlyLatencyCategory category_a(txn_a); // Local, SRR
    CockroachNetworkingOnlyLatencyCategory category_c(txn_c); // Remote, SRR

    // category_a matches txn_a (local, SRR)
    // but not txn_b because data replication differs (SRR vs MRR), and
    // not txn_c because locality to coordinator differs (local vs remote)
    // not txn_d because txn_d is MR (remote)
    EXPECT_TRUE(category_a.Matches(txn_a));
    EXPECT_FALSE(category_a.Matches(txn_b));
    EXPECT_FALSE(category_a.Matches(txn_c));
    EXPECT_FALSE(category_a.Matches(txn_d));

    // category_c matches txn_c but also txn_d, but not txn_e
    EXPECT_TRUE(category_c.Matches(txn_c));
    EXPECT_TRUE(category_c.Matches(txn_d));
    EXPECT_FALSE(category_c.Matches(txn_e));
}

// 2. Verify the math for calculated latency metrics in CockroachNetworkingOnlyLatencyCategory
//
// Math Explanations:
// Base constants from performance::environment:
// - kInRegionTxnReadTimeMs = 6.0 ms
// - kComputeTimeMs = 6.0 ms
// - kWRTTMs = 200.0 ms
TEST(CockroachNetworkingOnlyLatencyAndAbortEstimatorTest, PrecomputedCategoryLatencies) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    
    auto access_pattern_ro_local = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_ro_remote = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(0, 1, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_rw_local = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    auto access_pattern_rw_remote = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(0, 1, reg_pattern_rw, reg_pattern_rw);

    // Case 1: RO transaction, Local (0 WRTT)
    // success = read (6.0) + compute (6.0) + 0 * WRTT = 12.0 ms
    // no_contention_phase_1 = 0.0 * WRTT = 0.0 ms
    // read_timestamp_marked = success - no_contention_phase_1 = 12.0 ms
    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro_local(geo_local_srr, access_pattern_ro_local, "RO-Local");
    CockroachNetworkingOnlyLatencyCategory cat_ro_local(txn_ro_local);
    cat_ro_local.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_ro_local.success_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_ro_local.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(cat_ro_local.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_ro_local.read_timestamp_marked_ms, 12.0);
    EXPECT_DOUBLE_EQ(cat_ro_local.write_intent_stored_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_ro_local.no_contention_phase_2_ms, 0.0);

    // Case 2: RO transaction, Remote (1 WRTT)
    // success = read (6.0) + compute (6.0) + 1 * WRTT (200.0) = 212.0 ms
    // no_contention_phase_1 = 0.5 * WRTT (100.0) = 100.0 ms
    // read_timestamp_marked = success - no_contention_phase_1 = 112.0 ms
    TxnGeoCategory geo_remote_srr(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::SRR);
    TxnType txn_ro_remote(geo_remote_srr, access_pattern_ro_remote, "RO-Remote");
    CockroachNetworkingOnlyLatencyCategory cat_ro_remote(txn_ro_remote);
    cat_ro_remote.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_ro_remote.success_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_ro_remote.abort_latency_ptr)->kLatencyMs, 0.0);
    EXPECT_DOUBLE_EQ(cat_ro_remote.no_contention_phase_1_ms, 100.0);
    EXPECT_DOUBLE_EQ(cat_ro_remote.read_timestamp_marked_ms, 112.0);
    EXPECT_DOUBLE_EQ(cat_ro_remote.write_intent_stored_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_ro_remote.no_contention_phase_2_ms, 0.0);

    // Case 3: RW transaction, Local, SRR
    // Map: {0.0, 0.0, 0.0, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = compute (6.0) + read (6.0) = 12.0
    // write_intent_stored = write (6.0)
    // no_contention_phase_2 = 0.0
    // success = 18.0 ms
    TxnType txn_rw_local_srr(geo_local_srr, access_pattern_rw_local, "RW-Local-SRR");
    CockroachNetworkingOnlyLatencyCategory cat_rw_local_srr(txn_rw_local_srr);
    cat_rw_local_srr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_rw_local_srr.success_latency_ptr)->kLatencyMs, 18.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_srr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_srr.read_timestamp_marked_ms, 12.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_srr.write_intent_stored_ms, 6.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_srr.no_contention_phase_2_ms, 0.0);

    // Case 4: RW transaction, Remote, SRR
    // Map: {0.5, 1.0, 0.5, 0.0}
    // no_contention_phase_1 = 0.5 * 200 = 100.0
    // read_timestamp_marked = 1.0 * 200 + compute (6.0) + read (6.0) = 212.0
    // write_intent_stored = 0.5 * 200 + write (6.0) = 106.0
    // no_contention_phase_2 = 0.0
    // success = 418.0 ms
    TxnType txn_rw_remote_srr(geo_remote_srr, access_pattern_rw_remote, "RW-Remote-SRR");
    CockroachNetworkingOnlyLatencyCategory cat_rw_remote_srr(txn_rw_remote_srr);
    cat_rw_remote_srr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_rw_remote_srr.success_latency_ptr)->kLatencyMs, 418.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_srr.no_contention_phase_1_ms, 100.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_srr.read_timestamp_marked_ms, 212.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_srr.write_intent_stored_ms, 106.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_srr.no_contention_phase_2_ms, 0.0);

    // Case 5: RW transaction, Local, MRR
    // Map: {0.0, 0.0, 1.0, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = compute (6.0) + read (6.0) = 12.0
    // write_intent_stored = 1.0 * 200 + write (6.0) = 206.0
    // no_contention_phase_2 = 0.0
    // success = 218.0 ms
    TxnGeoCategory geo_local_mrr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::MRR);
    TxnType txn_rw_local_mrr(geo_local_mrr, access_pattern_rw_local, "RW-Local-MRR");
    CockroachNetworkingOnlyLatencyCategory cat_rw_local_mrr(txn_rw_local_mrr);
    cat_rw_local_mrr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_rw_local_mrr.success_latency_ptr)->kLatencyMs, 218.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_mrr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_mrr.read_timestamp_marked_ms, 12.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_mrr.write_intent_stored_ms, 206.0);
    EXPECT_DOUBLE_EQ(cat_rw_local_mrr.no_contention_phase_2_ms, 0.0);

    // Case 6: RW transaction, Remote, MRR
    // Map: {0.5, 1.0, 1.5, 0.0}
    // no_contention_phase_1 = 0.5 * 200 = 100.0
    // read_timestamp_marked = 1.0 * 200 + compute (6.0) + read (6.0) = 212.0
    // write_intent_stored = 1.5 * 200 + write (6.0) = 306.0
    // no_contention_phase_2 = 0.0
    // success = 618.0 ms
    TxnGeoCategory geo_remote_mrr(TxnDataDistribution::SR, TransactionLocality::Remote, TransactionDataReplication::MRR);
    TxnType txn_rw_remote_mrr(geo_remote_mrr, access_pattern_rw_remote, "RW-Remote-MRR");
    CockroachNetworkingOnlyLatencyCategory cat_rw_remote_mrr(txn_rw_remote_mrr);
    cat_rw_remote_mrr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_rw_remote_mrr.success_latency_ptr)->kLatencyMs, 618.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_mrr.no_contention_phase_1_ms, 100.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_mrr.read_timestamp_marked_ms, 212.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_mrr.write_intent_stored_ms, 306.0);
    EXPECT_DOUBLE_EQ(cat_rw_remote_mrr.no_contention_phase_2_ms, 0.0);

    // Case 7: RW transaction, Mixed read (Local) and write (Remote), SRR
    // distribution = {SR, MR}, locality = Home, replication = SRR
    // read_locality = Local, write_locality = Remote, replication = SRR
    // Map: {{CockroachLocality::Local, CockroachLocality::Remote, TransactionDataReplication::SRR}, {0.0, 0.5, 0.5, 0.0}}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = 0.5 * 200 + compute (6.0) + read (6.0) = 112.0
    // write_intent_stored = 0.5 * 200 + write (6.0) = 106.0
    // no_contention_phase_2 = 0.0
    // success = 218.0 ms
    auto access_pattern_rw_mr = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 1, reg_pattern_rw, reg_pattern_rw);
    TxnGeoCategory geo_mixed_srr(TxnDataDistribution(TxnDataDistribution::SR, TxnDataDistribution::MR), TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_rw_mixed_srr(geo_mixed_srr, access_pattern_rw_mr, "RW-Mixed-SRR");
    CockroachNetworkingOnlyLatencyCategory cat_rw_mixed_srr(txn_rw_mixed_srr);
    cat_rw_mixed_srr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_rw_mixed_srr.success_latency_ptr)->kLatencyMs, 218.0);
    EXPECT_DOUBLE_EQ(cat_rw_mixed_srr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_rw_mixed_srr.read_timestamp_marked_ms, 112.0);
    EXPECT_DOUBLE_EQ(cat_rw_mixed_srr.write_intent_stored_ms, 106.0);
    EXPECT_DOUBLE_EQ(cat_rw_mixed_srr.no_contention_phase_2_ms, 0.0);

    // Case 8: WO transaction, Local, SRR
    // Map: {0.0, 0.0, 0.0, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = compute (6.0) = 6.0
    // write_intent_stored = write (6.0) = 6.0
    // no_contention_phase_2 = 0.0
    // success = 12.0 ms
    auto reg_pattern_wo = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto access_pattern_wo_local = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_wo, reg_pattern_wo);
    TxnType txn_wo_local_srr(geo_local_srr, access_pattern_wo_local, "WO-Local-SRR");
    CockroachNetworkingOnlyLatencyCategory cat_wo_local_srr(txn_wo_local_srr);
    cat_wo_local_srr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_wo_local_srr.success_latency_ptr)->kLatencyMs, 12.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_srr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_srr.read_timestamp_marked_ms, 6.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_srr.write_intent_stored_ms, 6.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_srr.no_contention_phase_2_ms, 0.0);

    // Case 9: WO transaction, Remote, SRR
    // Map: {0.0, 0.5, 0.5, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = 0.5 * 200 + compute (6.0) = 106.0
    // write_intent_stored = 0.5 * 200 + write (6.0) = 106.0
    // no_contention_phase_2 = 0.0
    // success = 212.0 ms
    auto access_pattern_wo_remote = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(0, 1, reg_pattern_wo, reg_pattern_wo);
    TxnType txn_wo_remote_srr(geo_remote_srr, access_pattern_wo_remote, "WO-Remote-SRR");
    CockroachNetworkingOnlyLatencyCategory cat_wo_remote_srr(txn_wo_remote_srr);
    cat_wo_remote_srr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_wo_remote_srr.success_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_srr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_srr.read_timestamp_marked_ms, 106.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_srr.write_intent_stored_ms, 106.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_srr.no_contention_phase_2_ms, 0.0);

    // Case 10: WO transaction, Local, MRR
    // Map: {0.0, 0.0, 1.0, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = compute (6.0) = 6.0
    // write_intent_stored = 1.0 * 200 + write (6.0) = 206.0
    // no_contention_phase_2 = 0.0
    // success = 212.0 ms
    TxnType txn_wo_local_mrr(geo_local_mrr, access_pattern_wo_local, "WO-Local-MRR");
    CockroachNetworkingOnlyLatencyCategory cat_wo_local_mrr(txn_wo_local_mrr);
    cat_wo_local_mrr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_wo_local_mrr.success_latency_ptr)->kLatencyMs, 212.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_mrr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_mrr.read_timestamp_marked_ms, 6.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_mrr.write_intent_stored_ms, 206.0);
    EXPECT_DOUBLE_EQ(cat_wo_local_mrr.no_contention_phase_2_ms, 0.0);

    // Case 11: WO transaction, Remote, MRR
    // Map: {0.0, 0.5, 1.5, 0.0}
    // no_contention_phase_1 = 0.0
    // read_timestamp_marked = 0.5 * 200 + compute (6.0) = 106.0
    // write_intent_stored = 1.5 * 200 + write (6.0) = 306.0
    // no_contention_phase_2 = 0.0
    // success = 412.0 ms
    TxnType txn_wo_remote_mrr(geo_remote_mrr, access_pattern_wo_remote, "WO-Remote-MRR");
    CockroachNetworkingOnlyLatencyCategory cat_wo_remote_mrr(txn_wo_remote_mrr);
    cat_wo_remote_mrr.CalculateLatencies();

    EXPECT_DOUBLE_EQ(std::dynamic_pointer_cast<ConstantLatency>(cat_wo_remote_mrr.success_latency_ptr)->kLatencyMs, 412.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_mrr.no_contention_phase_1_ms, 0.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_mrr.read_timestamp_marked_ms, 106.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_mrr.write_intent_stored_ms, 306.0);
    EXPECT_DOUBLE_EQ(cat_wo_remote_mrr.no_contention_phase_2_ms, 0.0);
}

// 3. Verify estimator class GetPhaseLatencies method
TEST(CockroachNetworkingOnlyLatencyAndAbortEstimatorTest, EstimatorGetPhaseLatencies) {
    auto reg_pattern_ro = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    auto reg_pattern_rw = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto reg_pattern_wo = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);

    auto access_pattern_ro = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_ro, reg_pattern_ro);
    auto access_pattern_rw = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_rw, reg_pattern_rw);
    auto access_pattern_wo = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(1, 0, reg_pattern_wo, reg_pattern_wo);

    TxnGeoCategory geo_local_srr(TxnDataDistribution::SR, TransactionLocality::Home, TransactionDataReplication::SRR);
    TxnType txn_ro(geo_local_srr, access_pattern_ro, "RO-Local");
    TxnType txn_rw(geo_local_srr, access_pattern_rw, "RW-Local");
    TxnType txn_wo(geo_local_srr, access_pattern_wo, "WO-Local");

    std::vector<TxnTypeAndData> txn_types = {
        {txn_ro, 0.33},
        {txn_rw, 0.33},
        {txn_wo, 0.34}
    };
    auto workload = std::make_shared<Workload>(100, txn_types);
    auto db_size = std::make_shared<GlobalDBSize>(1, 100);

    CockroachNetworkingOnlyLatencyAndAbortEstimator estimator(db_size, *workload);

    // GetPhaseLatencies for RO
    auto phases_ro = estimator.GetPhaseLatencies(txn_ro);
    EXPECT_DOUBLE_EQ(phases_ro.no_contention_phase_1, 0.0);
    EXPECT_DOUBLE_EQ(phases_ro.read_timestamp_marked, 12.0);
    EXPECT_DOUBLE_EQ(phases_ro.write_intent_stored, 0.0);
    EXPECT_DOUBLE_EQ(phases_ro.no_contention_phase_2, 0.0);

    // GetPhaseLatencies for RW
    auto phases_rw = estimator.GetPhaseLatencies(txn_rw);
    EXPECT_DOUBLE_EQ(phases_rw.no_contention_phase_1, 0.0);
    EXPECT_DOUBLE_EQ(phases_rw.read_timestamp_marked, 12.0);
    EXPECT_DOUBLE_EQ(phases_rw.write_intent_stored, 6.0);
    EXPECT_DOUBLE_EQ(phases_rw.no_contention_phase_2, 0.0);

    // GetPhaseLatencies for WO
    auto phases_wo = estimator.GetPhaseLatencies(txn_wo);
    EXPECT_DOUBLE_EQ(phases_wo.no_contention_phase_1, 0.0);
    EXPECT_DOUBLE_EQ(phases_wo.read_timestamp_marked, 6.0);
    EXPECT_DOUBLE_EQ(phases_wo.write_intent_stored, 6.0);
    EXPECT_DOUBLE_EQ(phases_wo.no_contention_phase_2, 0.0);
}

} // namespace performance

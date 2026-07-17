#include <gtest/gtest.h>
#include <stdexcept>
#include <boost/math/special_functions/binomial.hpp>
#include "ConflictProbEvaluator.h"
#include "RegionalConflictProbEvaluator.h"
#include "TxnDataAccessPattern.h"
#include "DBSize.h"
#include "Workload.h"
#include "contention_utils.h"
#include "WorkloadJsonReader.h"

namespace performance {

class ConflictProbEvaluatorTest : public ::testing::Test {
protected:
    static double GetOverlapProbability(int total_region_count, int blocker_home_count, int blocker_remote_count,
                                        int blocked_home_count, int blocked_remote_count,
                                        int home_home_overlap_count, int home_remote_overlap_count,
                                        int remote_home_overlap_count, int remote_remote_overlap_count) {
        auto empty_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
        TxnHomeRemoteRegionDataAccessPattern pattern_a(blocker_home_count, blocker_remote_count, empty_pattern, empty_pattern);
        TxnHomeRemoteRegionDataAccessPattern pattern_b(blocked_home_count, blocked_remote_count, empty_pattern, empty_pattern);
        return ConflictProbEvaluator::GetOverlapProbability(
            total_region_count, pattern_a, pattern_b,
            home_home_overlap_count, home_remote_overlap_count,
            remote_home_overlap_count, remote_remote_overlap_count,
            std::nullopt
        );
    }
};

class DummyDataAccessPattern : public AbstractTxnDataAccessPattern {
public:
    virtual ~DummyDataAccessPattern() = default;
    unsigned int GetTotalReadKeyCount() const override { return 0; }
    unsigned int GetTotalWriteKeyCount() const override { return 0; }
};

// ==========================================
// 1. Scenario Probability Evaluation Tests
// ==========================================

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_ZeroRegions) {
    // 0 regions, no blocker/blocked home or remote regions.
    // The only possible scenario is (0, 0, 0, 0) which must happen with 1.0 probability.
    double prob = GetOverlapProbability(0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT_DOUBLE_EQ(prob, 1.0);
}

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_SingleRegion_PerfectOverlap) {
    // 1 region, blocker and blocked have 1 home region and 0 remote.
    // They must overlap on the home region, so (1, 0, 0, 0) has 1.0 probability.
    double prob = GetOverlapProbability(1, 1, 0, 1, 0, 1, 0, 0, 0);
    EXPECT_DOUBLE_EQ(prob, 1.0);
}

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_SingleRegion_NoOverlapExpected) {
    // 1 region, blocker and blocked have 1 home region.
    // The probability of them NOT overlapping (0, 0, 0, 0) is 0.0 because there is only 1 region.
    double prob = GetOverlapProbability(1, 1, 0, 1, 0, 0, 0, 0, 0);
    EXPECT_DOUBLE_EQ(prob, 0.0);
}

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_FiveRegions_HomeHomeRemoteRemote) {
    // The database has 5 regions.
    // Transaction A has 1 home region and 1 remote region (disjoint, chosen uniformly at random).
    // Let's assume A's assignment is fixed (e.g. Region 1 is home, Region 2 is remote).
    // Transaction B also has 1 home region and 1 remote region (disjoint, chosen uniformly at random).
    // We want the probability of the scenario (1, 0, 0, 1) overlap:
    // - B's home region is exactly A's home region (overlap count = 1).
    // - B's remote region is exactly A's remote region (overlap count = 1).
    // To compute this in real life:
    // B chooses its home region from the 5 regions (5 choices), and then its remote region
    // from the remaining 4 regions (4 choices), resulting in 5 * 4 = 20 total possible disjoint assignments.
    // Only 1 of these 20 assignments will have B's home match A's home and B's remote match A's remote.
    // Hence, the probability is 1 / 20 = 0.05.
    double prob = GetOverlapProbability(5, 1, 1, 1, 1, 1, 0, 0, 1);
    EXPECT_DOUBLE_EQ(prob, 0.05);
}

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_FiveRegions_NoOverlap) {
    // The database has 5 regions.
    // Transaction A has 1 home region (e.g. Region 1) and 1 remote region (e.g. Region 2).
    // Transaction B also has 1 home region and 1 remote region (disjoint, chosen uniformly at random).
    // We want the probability that B's regions do not overlap at all with A's.
    // To compute this in real life:
    // B must choose its home and remote regions from the 3 regions not accessed by A.
    // B can choose its home region from these 3 regions (3 choices), and its remote region
    // from the remaining 2 regions (2 choices). This gives 3 * 2 = 6 valid configurations.
    // The total possible disjoint assignments for B is 5 * 4 = 20.
    // Hence, the probability of zero overlap is 6 / 20 = 0.3.
    double prob = GetOverlapProbability(5, 1, 1, 1, 1, 0, 0, 0, 0);
    EXPECT_DOUBLE_EQ(prob, 0.3);
}

TEST_F(ConflictProbEvaluatorTest, ScenarioProb_InvalidOverlapCounts) {
    // Asking for home-home overlap count (2) larger than blocker home count (1).
    double prob = GetOverlapProbability(5, 1, 1, 1, 1, 2, 0, 0, 0);
    EXPECT_DOUBLE_EQ(prob, 0.0);
}


// ==========================================
// 2. Overall Conflict Evaluation Tests
// ==========================================

TEST_F(ConflictProbEvaluatorTest, OverallConflict_ZeroKeys) {
    // If blocker and blocked transactions do not read or write any keys (0 keys accessed),
    // then regardless of which regions they are assigned to, they cannot conflict because there are no
    // keys to conflict on.
    // Therefore, the overall conflict probability must be exactly 0.0 under all conditions.
    // Since home and remote regions are disjoint, the scenarios iterated in the evaluation loop
    // cover the complete space of all possible assignments (probabilities sum to exactly 1.0).
    // Thus, the conflict probability is 1.0 - 1.0 = 0.0.
    auto empty_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 1, empty_pattern, empty_pattern);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 1, empty_pattern, empty_pattern);
    GlobalDBSize db_size{5, 10};

    ConflictProbability prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);
    EXPECT_DOUBLE_EQ(prob.prob_rw, 0.0);
    EXPECT_DOUBLE_EQ(prob.prob_wr, 0.0);
    EXPECT_DOUBLE_EQ(prob.prob_ww, 0.0);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_ZeroRegions) {
    // blocker and blocked have 0 home and 0 remote regions. There should be 0 conflict.
    auto pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 2);
    TxnHomeRemoteRegionDataAccessPattern pattern_a(0, 0, pattern, pattern);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(0, 0, pattern, pattern);
    GlobalDBSize db_size{5, 10};

    ConflictProbability prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);
    EXPECT_DOUBLE_EQ(prob.prob_rw, 0.0);
    EXPECT_DOUBLE_EQ(prob.prob_wr, 0.0);
    EXPECT_DOUBLE_EQ(prob.prob_ww, 0.0);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_SingleRegion_Equivalence) {
    // The database has 1 region with 3 keys.
    // Both Transaction A (blocker) and Transaction B (blocked) have 1 home region and 0 remote regions.
    // Because there is only 1 region, they must both assign their home region to this single region.
    // So the overall conflict probability is exactly the regional conflict probability within this single region.
    // Let's compute the regional conflict probabilities manually from first principles:
    // - Blocker A reads 2 keys, writes 1 keys.
    // - Blocked B reads 1 key, writes 2 keys.
    //
    // 1. Read-Write Conflict (prob_rw):
    //    Blocker reads 2 keys. Blocked writes 2 keys.
    //    Total ways to choose 2 write keys from 3 is 3.
    //    Ways to choose 2 write keys that do not overlap with the 2 read keys of Blocker is 0.
    //    Probability of no overlap = 0.
    //    Probability of overlap = 1.
    //
    // 2. Write-Read Conflict (prob_wr):
    //    Blocker writes 1 keys. Blocked reads 1 key.
    //    Probability of overlap = 1/3.
    //
    // 3. Write-Write Conflict (prob_ww):
    //    Blocker writes 1 keys. Blocked writes 2 keys.
    //    Probability of overlap = 2/3.
    
    auto pattern_a_reg = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 1);
    auto pattern_b_reg = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 2);
    
    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 0, pattern_a_reg, pattern_a_reg);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 0, pattern_b_reg, pattern_b_reg);
    
    GlobalDBSize db_size{1, 3}; // 1 region, 3 keys

    ConflictProbability overall_prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);

    EXPECT_NEAR(overall_prob.prob_rw, 1.0, 1e-9);
    EXPECT_NEAR(overall_prob.prob_wr, 1./3., 1e-9);
    EXPECT_NEAR(overall_prob.prob_ww, 2./3., 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_TwoRegions_DisjointProbability) {
    // 2 regions total. Blocker and blocked each have 1 home region.
    // They overlap with probability 0.5.
    // Conflict probability should be exactly 0.5 * RegionalConflictProbability.

    // Regional probabilities, if we assume the home regions overlap:
    // RW: 1/10
    // WR: 1/10
    // WW: 1/10
    auto pattern_a_reg = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto pattern_b_reg = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    
    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 0, pattern_a_reg, pattern_a_reg);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 0, pattern_b_reg, pattern_b_reg);
    
    GlobalDBSize db_size{2, 10}; // 2 regions, 10 keys

    ConflictProbability overall_prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);
    ConflictProbability regional_prob = RegionalConflictProbEvaluator::Evaluate(*pattern_a_reg, *pattern_b_reg, 10);

    EXPECT_NEAR(overall_prob.prob_rw, 0.5 * 0.1, 1e-9);
    EXPECT_NEAR(overall_prob.prob_wr, 0.5 * 0.1, 1e-9);
    EXPECT_NEAR(overall_prob.prob_ww, 0.5 * 0.1, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_TwoRegions_DisjointProbability2) {
    // 2 regions total. Blocker has 1 home region. Blocked has a home and a remote region.
    // With 50% chance we have a home-home overlap.
    // With 50% chance we have a home-remote overlap.

    // Home-home overlap:
    // RW: 0
    // WR: 0
    // WW: 1

    // Home-remote overlap:
    // RW: 0
    // WR: 0.5
    // WW: 0.5

    // Overall:
    // RW: 0.5 * (0 + 0) = 0
    // WR: 0.5 * (0 + 0.5) = 0.25
    // WW: 0.5 * (1 + 0.5) = 0.75

    auto pattern_a_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 1);
    auto pattern_b_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 2);
    auto pattern_a_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(2, 1);
    auto pattern_b_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 0, pattern_a_home, pattern_a_remote);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 1, pattern_b_home, pattern_b_remote);

    GlobalDBSize db_size{2, 2}; // 2 regions, 2 keys per region

    ConflictProbability overall_prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);

    EXPECT_NEAR(overall_prob.prob_rw, 0.0, 1e-9);
    EXPECT_NEAR(overall_prob.prob_wr, 0.25, 1e-9);
    EXPECT_NEAR(overall_prob.prob_ww, 0.75, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_TwoRegions_HomeRemoteDisjointOverlap) {
    // In real life, a database has 2 regions with 10 keys per region.
    // Blocker A: 1 home region, 1 remote region (accessing R=1, W=1 on home; R=0, W=0 on remote).
    // Blocked B: 1 home region, 1 remote region (accessing R=0, W=0 on home; R=1, W=1 on remote).
    //
    // There are 2 possible disjoint assignments for B relative to A:
    // - Scenario 1 (Prob 0.5): H_B = H_A, R_B = R_A.
    //   Overlaps: k1=1 (home-home), k4=1 (remote-remote).
    //   Conflict only happens if there's overlap in accessed keys.
    //   Since B's home has 0 keys and B's remote has R=1, W=1 (but A's remote has 0 keys),
    //   there are no overlapping accessed keys in either region.
    //   So Scenario 1 conflict probability is 0.0 (no-conflict prob = 1.0).
    //
    // - Scenario 2 (Prob 0.5): H_B = R_A, R_B = H_A.
    //   Overlaps: k2=1 (home-remote), k3=1 (remote-home).
    //   A's home (H_A) overlaps with B's remote (R_B).
    //   H_A accesses R=1, W=1; R_B accesses R=1, W=1.
    //   The regional conflict probability for 10 keys is:
    //   prob_rw = 1 - C(9, 1)/C(10, 1) = 0.1.
    //   prob_wr = 1 - C(9, 1)/C(10, 1) = 0.1.
    //   prob_ww = 1 - C(9, 1)/C(10, 1) = 0.1.
    //   A's remote (R_A) overlaps with B's home (H_B), which has 0 keys (no conflict).
    //   So Scenario 2 no-conflict probability is:
    //   conflict_rw = 0.1
    //   conflict_wr = 0.1
    //   conflict_ww = 0.1
    //
    // Combine scenarios:
    // overall_conflict = 0.1 * 0.5 = 0.05.
    
    auto pattern_a_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto pattern_a_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    auto pattern_b_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    auto pattern_b_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 1, pattern_a_home, pattern_a_remote);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 1, pattern_b_home, pattern_b_remote);

    GlobalDBSize db_size{2, 10}; // 2 regions, 10 keys per region

    ConflictProbability overall_prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);

    EXPECT_NEAR(overall_prob.prob_rw, 0.05, 1e-9);
    EXPECT_NEAR(overall_prob.prob_wr, 0.05, 1e-9);
    EXPECT_NEAR(overall_prob.prob_ww, 0.05, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, OverallConflict_ThreeRegions_HomeRemoteDisjointOverlap) {
    // The database has 3 regions with 10 keys per region.
    // Blocker A: 2 home regions, 1 remote region (accessing R=1, W=1 on home; R=0, W=0 on remote).
    // Blocked B: 1 home region, 1 remote region (accessing R=1, W=1 on home; R=0, W=0 on remote).
    //
    // Conflict can only occur in a region if both A and B access home keys in it.
    // The probability of the home regions overlapping is 2/3.
    // If this happens, then the probability of conflicts is
    // RW: 1/10
    // WR: 1/10
    // WW: 1/10
    //
    // So overall, the probability of conflicts is:
    // RW: WR: WW: 0.1 * 2/3 = 2 / 30 = 1 / 15

    auto pattern_a_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto pattern_a_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    auto pattern_b_home = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto pattern_b_remote = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);

    TxnHomeRemoteRegionDataAccessPattern pattern_a(2, 1, pattern_a_home, pattern_a_remote);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 1, pattern_b_home, pattern_b_remote);

    GlobalDBSize db_size{3, 10}; // 3 regions, 10 keys per region

    ConflictProbability overall_prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);

    EXPECT_NEAR(overall_prob.prob_rw, 1.0 / 15.0, 1e-9);
    EXPECT_NEAR(overall_prob.prob_wr, 1.0 / 15.0, 1e-9);
    EXPECT_NEAR(overall_prob.prob_ww, 1.0 / 15.0, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, ThrowsOnUnsupportedPatterns) {
    auto home_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto remote_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    
    TxnHomeRemoteRegionDataAccessPattern valid_pattern(1, 1, home_pattern, remote_pattern);
    DummyDataAccessPattern invalid_pattern;
    
    GlobalDBSize db_size{100, 10};

    // First argument invalid
    EXPECT_THROW({
        ConflictProbEvaluator::Evaluate(invalid_pattern, valid_pattern, db_size);
    }, std::invalid_argument);

    // Second argument invalid
    EXPECT_THROW({
        ConflictProbEvaluator::Evaluate(valid_pattern, invalid_pattern, db_size);
    }, std::invalid_argument);

    // Both arguments invalid
    EXPECT_THROW({
        ConflictProbEvaluator::Evaluate(invalid_pattern, invalid_pattern, db_size);
    }, std::invalid_argument);
}

TEST_F(ConflictProbEvaluatorTest, EvaluateGlobalPattern) {
    GlobalDBSize db_size{3, 100}; // 300 total keys
    
    // Blocker: GlobalPattern accessing 10 reads, 20 writes
    TxnGlobalDataAccessPattern blocker(10, 20);
    // Blocked: GlobalPattern accessing 5 reads, 15 writes
    TxnGlobalDataAccessPattern blocked(5, 15);

    ConflictProbability prob = ConflictProbEvaluator::Evaluate(blocker, blocked, db_size);

    // Assert that we calculate correct overlap probabilities over 300 total keys
    // prob_rw = 1 - (300 - 10 choose 15) / (300 choose 15)
    EXPECT_NEAR(prob.prob_rw, 0.4060754589055655, 1e-9);
    // prob_wr = 1 - (300 - 20 choose 5) / (300 choose 5)
    EXPECT_NEAR(prob.prob_wr, 0.29345632298652435, 1e-9);
    // prob_ww = 1 - (300 - 20 choose 15) / (300 choose 15)
    EXPECT_NEAR(prob.prob_ww, 0.6538073975532646, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, ThrowsOnMixedPatterns) {
    auto home_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto remote_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0);
    TxnHomeRemoteRegionDataAccessPattern regional_pat(1, 1, home_pattern, remote_pattern);
    TxnGlobalDataAccessPattern global_pat(10, 20);

    GlobalDBSize db_size{3, 100};

    // Blocker regional, blocked global -> should throw
    EXPECT_THROW({
        ConflictProbEvaluator::Evaluate(regional_pat, global_pat, db_size);
    }, std::invalid_argument);

    // Blocker global, blocked regional -> should throw
    EXPECT_THROW({
        ConflictProbEvaluator::Evaluate(global_pat, regional_pat, db_size);
    }, std::invalid_argument);
}

TEST_F(ConflictProbEvaluatorTest, PerTableConflictTest) {
    auto global_a_1 = std::make_shared<TxnGlobalDataAccessPattern>(2, 3);
    auto global_b_1 = std::make_shared<TxnGlobalDataAccessPattern>(1, 2);

    auto global_a_2 = std::make_shared<TxnGlobalDataAccessPattern>(0, 1);
    auto global_b_2 = std::make_shared<TxnGlobalDataAccessPattern>(4, 0);

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_a = {
        {"table1", global_a_1},
        {"table2", global_a_2}
    };
    TxnPerTableDataAccessPattern blocker(map_a);

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_b = {
        {"table1", global_b_1},
        {"table2", global_b_2}
    };
    TxnPerTableDataAccessPattern blocked(map_b);

    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    auto db_size_t1 = std::make_shared<const GlobalDBSize>(3, 100);
    auto db_size_t2 = std::make_shared<const GlobalDBSize>(3, 100);
    table_sizes["table1"] = db_size_t1;
    table_sizes["table2"] = db_size_t2;
    MultiTableDBSize db_size(3, table_sizes);

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(blocker, blocked, db_size);

    ConflictProbability cp1 = ConflictProbEvaluator::Evaluate(*global_a_1, *global_b_1, *db_size_t1);
    ConflictProbability cp2 = ConflictProbEvaluator::Evaluate(*global_a_2, *global_b_2, *db_size_t2);

    EXPECT_DOUBLE_EQ(cp.prob_rw, 1.0 - (1.0 - cp1.prob_rw) * (1.0 - cp2.prob_rw));
    EXPECT_DOUBLE_EQ(cp.prob_wr, 1.0 - (1.0 - cp1.prob_wr) * (1.0 - cp2.prob_wr));
    EXPECT_DOUBLE_EQ(cp.prob_ww, 1.0 - (1.0 - cp1.prob_ww) * (1.0 - cp2.prob_ww));
}

TEST_F(ConflictProbEvaluatorTest, PerTableConflictDifferentSizesTest) {
    auto global_a_1 = std::make_shared<TxnGlobalDataAccessPattern>(2, 3);
    auto global_b_1 = std::make_shared<TxnGlobalDataAccessPattern>(1, 2);

    auto global_a_2 = std::make_shared<TxnGlobalDataAccessPattern>(0, 1);
    auto global_b_2 = std::make_shared<TxnGlobalDataAccessPattern>(4, 0);

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_a = {
        {"table1", global_a_1},
        {"table2", global_a_2}
    };
    TxnPerTableDataAccessPattern blocker(map_a);

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_b = {
        {"table1", global_b_1},
        {"table2", global_b_2}
    };
    TxnPerTableDataAccessPattern blocked(map_b);

    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    auto db_size_t1 = std::make_shared<const GlobalDBSize>(3, 100);
    auto db_size_t2 = std::make_shared<const GlobalDBSize>(3, 50);
    table_sizes["table1"] = db_size_t1;
    table_sizes["table2"] = db_size_t2;
    MultiTableDBSize db_size(3, table_sizes);

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(blocker, blocked, db_size);

    ConflictProbability cp1 = ConflictProbEvaluator::Evaluate(*global_a_1, *global_b_1, *db_size_t1);
    ConflictProbability cp2 = ConflictProbEvaluator::Evaluate(*global_a_2, *global_b_2, *db_size_t2);

    EXPECT_DOUBLE_EQ(cp.prob_rw, 1.0 - (1.0 - cp1.prob_rw) * (1.0 - cp2.prob_rw));
    EXPECT_DOUBLE_EQ(cp.prob_wr, 1.0 - (1.0 - cp1.prob_wr) * (1.0 - cp2.prob_wr));
    EXPECT_DOUBLE_EQ(cp.prob_ww, 1.0 - (1.0 - cp1.prob_ww) * (1.0 - cp2.prob_ww));
}

TEST_F(ConflictProbEvaluatorTest, PerTableJsonParsingTest) {
    Json::Value val;
    val["distribution"] = "SR";
    val["locality"] = "Home";
    val["replication"] = "SRR";
    val["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["read_key_count"] = 5;
    val["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["write_key_count"] = 2;
    val["PerTablePattern"]["tables"]["orders"]["GlobalPattern"]["read_key_count"] = 10;
    val["PerTablePattern"]["tables"]["orders"]["GlobalPattern"]["write_key_count"] = 0;

    auto txn_type = TxnType::FromJson(val);
    auto per_table = std::dynamic_pointer_cast<const TxnPerTableDataAccessPattern>(txn_type.kTxnDataAccessPattern);
    ASSERT_NE(per_table, nullptr);
    ASSERT_EQ(per_table->patterns.size(), 2);

    auto it_users = per_table->patterns.find("users");
    ASSERT_NE(it_users, per_table->patterns.end());
    auto users_global = std::dynamic_pointer_cast<const TxnGlobalDataAccessPattern>(it_users->second);
    ASSERT_NE(users_global, nullptr);
    EXPECT_EQ(users_global->kReadKeyCount, 5);
    EXPECT_EQ(users_global->kWriteKeyCount, 2);

    auto it_orders = per_table->patterns.find("orders");
    ASSERT_NE(it_orders, per_table->patterns.end());
    auto orders_global = std::dynamic_pointer_cast<const TxnGlobalDataAccessPattern>(it_orders->second);
    ASSERT_NE(orders_global, nullptr);
    EXPECT_EQ(orders_global->kReadKeyCount, 10);
    EXPECT_EQ(orders_global->kWriteKeyCount, 0);
}

TEST_F(ConflictProbEvaluatorTest, PerTableWorkloadWithGlobalDBSizeThrowsTest) {
    Json::Value val;
    val["name"] = "test_invalid_per_table_workload";

    val["db_size"]["region_count"] = 3;
    val["db_size"]["keys_per_region_count"] = 100;

    val["txn_per_second"] = 100;

    Json::Value txn;
    txn["proportion"] = 1.0;
    txn["distribution"] = "SR";
    txn["locality"] = "Home";
    txn["replication"] = "SRR";
    txn["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["read_key_count"] = 5;
    txn["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["write_key_count"] = 2;

    val["txn_types"].append(txn);

    EXPECT_THROW({
        BenchmarkWorkload::FromJson(val);
    }, std::invalid_argument);
}

TEST_F(ConflictProbEvaluatorTest, PerTableWorkloadWithMultiTableDBSizePassesTest) {
    Json::Value val;
    val["name"] = "test_valid_per_table_workload";

    val["db_size"]["region_count"] = 3;
    val["db_size"]["tables"]["users"]["keys_per_region_count"] = 100;

    val["txn_per_second"] = 100;

    Json::Value txn;
    txn["proportion"] = 1.0;
    txn["distribution"] = "SR";
    txn["locality"] = "Home";
    txn["replication"] = "SRR";
    txn["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["read_key_count"] = 5;
    txn["PerTablePattern"]["tables"]["users"]["GlobalPattern"]["write_key_count"] = 2;

    val["txn_types"].append(txn);

    EXPECT_NO_THROW({
        auto bw = BenchmarkWorkload::FromJson(val);
        EXPECT_EQ(bw.db_size->kRegionCount, 3);
        EXPECT_NE(dynamic_cast<const MultiTableDBSize*>(bw.db_size.get()), nullptr);
    });
}

TEST_F(ConflictProbEvaluatorTest, MultiTableDBSizeRegionCountValidationTest) {
    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    table_sizes["users"] = std::make_shared<const GlobalDBSize>(3, 100);
    table_sizes["orders"] = std::make_shared<const GlobalDBSize>(4, 100);

    EXPECT_THROW({
        MultiTableDBSize db_size(3, table_sizes);
    }, std::invalid_argument);
}

TEST(ContentionUtilsTest, GetProbOfKeyOverlapOverflow) {
    // Large values that cause binomial_coefficient to overflow double limit (~1.79e308)
    EXPECT_THROW({
        GetProbOfKeyOverlap(1000000, 100, 10000);
    }, std::overflow_error);
}

TEST_F(ConflictProbEvaluatorTest, RegionXConstructorAssertionTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto empty_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);

    // Constructor should not throw if home count is 1 and region X is true
    EXPECT_NO_THROW({
        TxnHomeRemoteRegionDataAccessPattern p(1, 0, reg_pattern, empty_pattern, true);
    });

    // Constructor should throw std::invalid_argument if home count is not 1 and region X is true
    EXPECT_THROW({
        TxnHomeRemoteRegionDataAccessPattern p(2, 0, reg_pattern, empty_pattern, true);
    }, std::invalid_argument);

    EXPECT_THROW({
        TxnHomeRemoteRegionDataAccessPattern p(0, 0, empty_pattern, empty_pattern, true);
    }, std::invalid_argument);
}

TEST_F(ConflictProbEvaluatorTest, RegionXJsonParsingTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);

    // Parsing valid JSON with home_region_is_region_X: true
    Json::Value val_camel;
    val_camel["home_region_count"] = 1;
    val_camel["remote_region_count"] = 0;
    val_camel["home_region_pattern"]["FixedUniformPattern"]["read_key_count"] = 1;
    val_camel["home_region_pattern"]["FixedUniformPattern"]["write_key_count"] = 1;
    val_camel["home_region_is_region_X"] = true;

    auto p1 = TxnHomeRemoteRegionDataAccessPattern::FromJson(val_camel);
    EXPECT_TRUE(p1->kHomeRegionIsRegionX);

    // Parsing valid JSON with home_region_is_region_x: true
    Json::Value val_lower;
    val_lower["home_region_count"] = 1;
    val_lower["remote_region_count"] = 0;
    val_lower["home_region_pattern"]["FixedUniformPattern"]["read_key_count"] = 1;
    val_lower["home_region_pattern"]["FixedUniformPattern"]["write_key_count"] = 1;
    val_lower["home_region_is_region_x"] = true;

    auto p2 = TxnHomeRemoteRegionDataAccessPattern::FromJson(val_lower);
    EXPECT_TRUE(p2->kHomeRegionIsRegionX);

    // Parsing invalid JSON with home_region_is_region_X: true and home_region_count: 2 should throw
    Json::Value val_invalid;
    val_invalid["home_region_count"] = 2;
    val_invalid["remote_region_count"] = 0;
    val_invalid["home_region_pattern"]["FixedUniformPattern"]["read_key_count"] = 1;
    val_invalid["home_region_pattern"]["FixedUniformPattern"]["write_key_count"] = 1;
    val_invalid["home_region_is_region_X"] = true;

    EXPECT_THROW({
        TxnHomeRemoteRegionDataAccessPattern::FromJson(val_invalid);
    }, std::invalid_argument);
}

TEST_F(ConflictProbEvaluatorTest, RegionXConflictProbEvaluationTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto empty_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);

    // Blocker: home count = 1, remote count = 0, is_region_X = true
    auto hr_blocker = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0, reg_pattern, empty_pattern, true
    );

    // Blocked: home count = 1, remote count = 0, is_region_X = true
    auto hr_blocked = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0, reg_pattern, empty_pattern, true
    );

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_a = {
        {"table1", hr_blocker}
    };
    TxnPerTableDataAccessPattern blocker(map_a);

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_b = {
        {"table1", hr_blocked}
    };
    TxnPerTableDataAccessPattern blocked(map_b);

    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    auto db_size_t1 = std::make_shared<const GlobalDBSize>(3, 100); // 3 regions, 100 keys per region
    table_sizes["table1"] = db_size_t1;
    MultiTableDBSize db_size(3, table_sizes);

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(blocker, blocked, db_size);

    // Expected probability:
    // prob_of_matching_X = 1.0 / 3.0
    // matching: regional conflict = 0.01 -> no-conflict = 0.99
    // non-matching: conflict = 0.0 -> no-conflict = 1.0
    // no_conflict = (1.0/3.0) * 0.99 + (2.0/3.0) * 1.0 = 0.996666...
    // conflict_prob = 1.0 - 0.996666... = 1.0 / 300.0
    EXPECT_NEAR(cp.prob_rw, 1.0 / 300.0, 1e-9);
    EXPECT_NEAR(cp.prob_wr, 1.0 / 300.0, 1e-9);
    EXPECT_NEAR(cp.prob_ww, 1.0 / 300.0, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, RegionXThreeTablesConflictTest) {
    auto reg_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1);
    auto empty_pattern = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);

    // blocker & blocked patterns for table1, table2, table3
    auto hr_pat = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0, reg_pattern, empty_pattern, true
    );

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> map_a = {
        {"table1", hr_pat},
        {"table2", hr_pat},
        {"table3", hr_pat}
    };
    TxnPerTableDataAccessPattern blocker(map_a);
    TxnPerTableDataAccessPattern blocked(map_a);

    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    auto db_size_t = std::make_shared<const GlobalDBSize>(3, 100); // 3 regions, 100 keys per region
    table_sizes["table1"] = db_size_t;
    table_sizes["table2"] = db_size_t;
    table_sizes["table3"] = db_size_t;
    MultiTableDBSize db_size(3, table_sizes);

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(blocker, blocked, db_size);

    // Expected probability:
    // prob_of_matching_X = 1 / 3
    // matching:
    //   Each table has conflict prob = 0.01 -> no conflict = 0.99
    //   no conflict matching = 0.99^3 = 0.970299
    // non-matching:
    //   no conflict non-matching = 1.0
    // Overall no conflict = (1/3) * 0.970299 + (2/3) * 1.0 = 0.99009966666...
    // Overall conflict = 1 - 0.99009966666... = 0.009900333333...
    double expected_conflict = (1.0 - std::pow(0.99, 3)) / 3.0;
    EXPECT_NEAR(cp.prob_rw, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_wr, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_ww, expected_conflict, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, RegionXNewOrderHomeSelfConflictTest) {
    auto pat_w = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0,
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0),
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0),
        true
    );
    auto pat_d = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0,
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 1),
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0),
        true
    );
    auto pat_c = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0,
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(1, 0),
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0),
        true
    );
    auto pat_i = std::make_shared<TxnGlobalDataAccessPattern>(10, 0);
    auto pat_s = std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        1, 0,
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(10, 10),
        std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0),
        true
    );

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> maps = {
        {"Warehouse", pat_w},
        {"District", pat_d},
        {"Customer", pat_c},
        {"Item", pat_i},
        {"Stock", pat_s}
    };
    TxnPerTableDataAccessPattern new_order_home(maps);

    std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
    table_sizes["Warehouse"] = std::make_shared<const GlobalDBSize>(3, 3);
    table_sizes["District"] = std::make_shared<const GlobalDBSize>(3, 30);
    table_sizes["Customer"] = std::make_shared<const GlobalDBSize>(3, 90000);
    table_sizes["Item"] = std::make_shared<const GlobalDBSize>(3, 33333);
    table_sizes["Stock"] = std::make_shared<const GlobalDBSize>(3, 300000);
    MultiTableDBSize db_size(3, table_sizes);

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(new_order_home, new_order_home, db_size);

    double p_district = GetProbOfKeyOverlap(30, 1, 1);
    double p_stock = GetProbOfKeyOverlap(300000, 10, 10);

    double expected_conflict = (1.0 - (1.0 - p_district) * (1.0 - p_stock)) / 3.0;

    EXPECT_NEAR(expected_conflict, 0.011219, 1e-5);

    EXPECT_NEAR(cp.prob_rw, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_wr, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_ww, expected_conflict, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, RegionXNewOrderHomeRealWorkloadTest) {
    auto bw = WorkloadJsonReader::ReadWorkload("workloads/TPCC-style-MRR/tpcc_workload_10tps_3W.json");
    ASSERT_TRUE(bw != nullptr);
    ASSERT_TRUE(bw->workload != nullptr);
    ASSERT_TRUE(bw->db_size != nullptr);

    const auto& txn_types = bw->workload->kTxnTypes;
    ASSERT_GE(txn_types.size(), 1);

    const auto& new_order_home = txn_types[0].kTxnType;
    ASSERT_EQ(new_order_home.kName, "NewOrder-Home");

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(
        *new_order_home.kTxnDataAccessPattern,
        *new_order_home.kTxnDataAccessPattern,
        *bw->db_size
    );

    double p_district = GetProbOfKeyOverlap(30, 1, 1);
    double p_stock = GetProbOfKeyOverlap(300000, 10, 10);
    double expected_conflict = (1.0 - (1.0 - p_district) * (1.0 - p_stock)) / 3.0;

    EXPECT_NEAR(expected_conflict, 0.011219, 1e-5);

    EXPECT_NEAR(cp.prob_rw, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_wr, expected_conflict, 1e-9);
    EXPECT_NEAR(cp.prob_ww, expected_conflict, 1e-9);
}

TEST_F(ConflictProbEvaluatorTest, RegionXAllTPCCTransactionsConflictTest) {
    auto bw = WorkloadJsonReader::ReadWorkload("workloads/TPCC-style-MRR/tpcc_workload_10tps_3W.json");
    ASSERT_TRUE(bw != nullptr);
    ASSERT_TRUE(bw->workload != nullptr);
    ASSERT_TRUE(bw->db_size != nullptr);

    const auto& txn_types = bw->workload->kTxnTypes;
    for (size_t i = 0; i < txn_types.size(); ++i) {
        for (size_t j = 0; j < txn_types.size(); ++j) {
            ConflictProbability cp = ConflictProbEvaluator::Evaluate(
                *txn_types[i].kTxnType.kTxnDataAccessPattern,
                *txn_types[j].kTxnType.kTxnDataAccessPattern,
                *bw->db_size
            );
            std::cout << "txn " << i << " vs " << j << ": rw=" << cp.prob_rw << ", wr=" << cp.prob_wr << ", ww=" << cp.prob_ww << "\n";
            EXPECT_GE(cp.prob_rw, 0.0);
            EXPECT_LE(cp.prob_rw, 1.0);
            EXPECT_GE(cp.prob_wr, 0.0);
            EXPECT_LE(cp.prob_wr, 1.0);
            EXPECT_GE(cp.prob_ww, 0.0);
            EXPECT_LE(cp.prob_ww, 1.0);
        }
    }
}

TEST_F(ConflictProbEvaluatorTest, RegionXNewOrderRemoteVsNewOrderHomeTest) {
    auto bw = WorkloadJsonReader::ReadWorkload("workloads/TPCC-style-MRR/tpcc_workload_10tps_3W.json");
    ASSERT_TRUE(bw != nullptr);
    ASSERT_TRUE(bw->workload != nullptr);
    ASSERT_TRUE(bw->db_size != nullptr);

    const auto& txn_types = bw->workload->kTxnTypes;
    ASSERT_GE(txn_types.size(), 2);

    const auto& new_order_remote = txn_types[1].kTxnType;
    const auto& new_order_home = txn_types[0].kTxnType;
    ASSERT_EQ(new_order_remote.kName, "NewOrder-Remote");
    ASSERT_EQ(new_order_home.kName, "NewOrder-Home");

    ConflictProbability cp = ConflictProbEvaluator::Evaluate(
        *new_order_remote.kTxnDataAccessPattern,
        *new_order_home.kTxnDataAccessPattern,
        *bw->db_size
    );

    double expected_conflict = 0.0112189;
    EXPECT_NEAR(cp.prob_rw, expected_conflict, 1e-6);
    EXPECT_NEAR(cp.prob_wr, expected_conflict, 1e-6);
    EXPECT_NEAR(cp.prob_ww, expected_conflict, 1e-6);
}

TEST_F(ConflictProbEvaluatorTest, EvaluateAtLeastTwoKeysTest) {
    auto pattern_a = std::make_shared<TxnGlobalDataAccessPattern>(10, 5);
    auto pattern_b = std::make_shared<TxnGlobalDataAccessPattern>(8, 4);
    GlobalDBSize db_size(2, 1000);

    ConflictProbability cp1 = ConflictProbEvaluator::Evaluate(*pattern_a, *pattern_b, db_size);
    ConflictProbability cp2 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*pattern_a, *pattern_b, db_size);

    EXPECT_DOUBLE_EQ(cp2.prob_rw, cp1.prob_rw * cp1.prob_rw);
    EXPECT_DOUBLE_EQ(cp2.prob_wr, cp1.prob_wr * cp1.prob_wr);
    EXPECT_DOUBLE_EQ(cp2.prob_ww, cp1.prob_ww * cp1.prob_ww);

    // Test that conflict probability on 2 keys is 0 if either txn accesses at most 1 key in total
    auto pattern_c = std::make_shared<TxnGlobalDataAccessPattern>(1, 0); // 1 key accessed (read)
    ConflictProbability cp3 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*pattern_a, *pattern_c, db_size);
    EXPECT_DOUBLE_EQ(cp3.prob_rw, 0.0);
    EXPECT_DOUBLE_EQ(cp3.prob_wr, 0.0);
    EXPECT_DOUBLE_EQ(cp3.prob_ww, 0.0);

    auto pattern_d = std::make_shared<TxnGlobalDataAccessPattern>(0, 1); // 1 key accessed (write)
    ConflictProbability cp4 = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*pattern_d, *pattern_b, db_size);
    EXPECT_DOUBLE_EQ(cp4.prob_rw, 0.0);
    EXPECT_DOUBLE_EQ(cp4.prob_wr, 0.0);
    EXPECT_DOUBLE_EQ(cp4.prob_ww, 0.0);

    // Test fine-grained check: pattern_e (reads=5, writes=1), pattern_f (reads=1, writes=5)
    auto pattern_e = std::make_shared<TxnGlobalDataAccessPattern>(5, 1);
    auto pattern_f = std::make_shared<TxnGlobalDataAccessPattern>(1, 5);
    ConflictProbability cp_single = ConflictProbEvaluator::Evaluate(*pattern_e, *pattern_f, db_size);
    ConflictProbability cp_two = ConflictProbEvaluator::EvaluateAtLeastTwoKeys(*pattern_e, *pattern_f, db_size);

    EXPECT_GT(cp_two.prob_rw, 0.0);        // blocker reads = 5, blocked writes = 5
    EXPECT_DOUBLE_EQ(cp_two.prob_rw, cp_single.prob_rw * cp_single.prob_rw);
    EXPECT_DOUBLE_EQ(cp_two.prob_wr, 0.0); // blocker writes = 1 <= 1
    EXPECT_DOUBLE_EQ(cp_two.prob_ww, 0.0); // blocker writes = 1 <= 1
}

}


#include <gtest/gtest.h>
#include <stdexcept>
#include "RegionalConflictProbEvaluator.h"
#include "TxnRegionalDataAccessPattern.h"

namespace performance {

class MockUnsupportedRegionalDataAccessPattern : public AbstractTxnRegionalDataAccessPattern {
public:
    virtual ~MockUnsupportedRegionalDataAccessPattern() = default;
};

TEST(RegionalConflictProbEvaluatorTest, ReturnsZeroProbabilitiesWhenNoKeysAreAccessed) {
    FixedUniformTxnRegionalDataAccessPattern pattern_blocker(0, 0);
    FixedUniformTxnRegionalDataAccessPattern pattern_blocked(0, 0);
    int keys_per_region = 50;

    EXPECT_NO_THROW({
        ConflictProbability prob = RegionalConflictProbEvaluator::Evaluate(
            pattern_blocker, pattern_blocked, keys_per_region
        );
        EXPECT_DOUBLE_EQ(prob.prob_rw, 0.0);
        EXPECT_DOUBLE_EQ(prob.prob_wr, 0.0);
        EXPECT_DOUBLE_EQ(prob.prob_ww, 0.0);
    });
}

TEST(RegionalConflictProbEvaluatorTest, CalculatesCorrectOverlapProbabilities) {
    FixedUniformTxnRegionalDataAccessPattern pattern_blocker(2, 1);
    FixedUniformTxnRegionalDataAccessPattern pattern_blocked(3, 1);
    int keys_per_region = 3;

    EXPECT_NO_THROW({
        ConflictProbability prob = RegionalConflictProbEvaluator::Evaluate(
            pattern_blocker, pattern_blocked, keys_per_region
        );
        EXPECT_NEAR(prob.prob_rw, 2./3., 1e-9);
        EXPECT_NEAR(prob.prob_wr, 1.0, 1e-9);
        EXPECT_NEAR(prob.prob_ww, 1./3., 1e-9);
    });
}

TEST(RegionalConflictProbEvaluatorTest, CalculatesCorrectOverlapProbabilities2) {
    FixedUniformTxnRegionalDataAccessPattern pattern_blocker(3, 1);
    FixedUniformTxnRegionalDataAccessPattern pattern_blocked(2, 2);
    int keys_per_region = 3;

    EXPECT_NO_THROW({
        ConflictProbability prob = RegionalConflictProbEvaluator::Evaluate(
            pattern_blocker, pattern_blocked, keys_per_region
        );
        EXPECT_NEAR(prob.prob_rw, 1.0, 1e-9);
        EXPECT_NEAR(prob.prob_wr, 2./3., 1e-9);
        EXPECT_NEAR(prob.prob_ww, 2./3., 1e-9);
    });
}

TEST(RegionalConflictProbEvaluatorTest, CalculatesCorrectOverlapProbabilities_WriteOnly) {
    FixedUniformTxnRegionalDataAccessPattern pattern_blocker(0, 2);
    FixedUniformTxnRegionalDataAccessPattern pattern_blocked(0, 2);
    int keys_per_region = 3;

    EXPECT_NO_THROW({
        ConflictProbability prob = RegionalConflictProbEvaluator::Evaluate(
            pattern_blocker, pattern_blocked, keys_per_region
        );
        EXPECT_NEAR(prob.prob_rw, 0.0, 1e-9);
        EXPECT_NEAR(prob.prob_wr, 0.0, 1e-9);
        EXPECT_NEAR(prob.prob_ww, 1.0, 1e-9);
    });
}

TEST(RegionalConflictProbEvaluatorTest, ThrowsInvalidArgumentWhenBlockerIsUnsupported) {
    MockUnsupportedRegionalDataAccessPattern invalid_blocker;
    FixedUniformTxnRegionalDataAccessPattern valid_blocked(2, 1);
    int keys_per_region = 100;

    EXPECT_THROW({
        RegionalConflictProbEvaluator::Evaluate(invalid_blocker, valid_blocked, keys_per_region);
    }, std::invalid_argument);
}

TEST(RegionalConflictProbEvaluatorTest, ThrowsInvalidArgumentWhenBlockedIsUnsupported) {
    FixedUniformTxnRegionalDataAccessPattern valid_blocker(1, 0);
    MockUnsupportedRegionalDataAccessPattern invalid_blocked;
    int keys_per_region = 100;

    EXPECT_THROW({
        RegionalConflictProbEvaluator::Evaluate(valid_blocker, invalid_blocked, keys_per_region);
    }, std::invalid_argument);
}

TEST(RegionalConflictProbEvaluatorTest, ThrowsInvalidArgumentWhenBothAreUnsupported) {
    MockUnsupportedRegionalDataAccessPattern invalid_blocker;
    MockUnsupportedRegionalDataAccessPattern invalid_blocked;
    int keys_per_region = 100;

    EXPECT_THROW({
        RegionalConflictProbEvaluator::Evaluate(invalid_blocker, invalid_blocked, keys_per_region);
    }, std::invalid_argument);
}

}

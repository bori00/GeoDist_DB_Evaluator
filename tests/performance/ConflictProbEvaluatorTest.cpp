#include <gtest/gtest.h>
#include <stdexcept>
#include "ConflictProbEvaluator.h"
#include "TxnDataAccessPattern.h"
#include "DBSize.h"

namespace performance {

class DummyDataAccessPattern : public AbstractTxnDataAccessPattern {
public:
    virtual ~DummyDataAccessPattern() = default;
};

TEST(ConflictProbEvaluatorTest, SupportsTxnHomeRemoteRegionDataAccessPattern) {
    FixedUniformTxnRegionalDataAccessPattern home_pattern(1, 1);
    FixedUniformTxnRegionalDataAccessPattern remote_pattern(1, 0);
    
    TxnHomeRemoteRegionDataAccessPattern pattern_a(1, 1, home_pattern, remote_pattern);
    TxnHomeRemoteRegionDataAccessPattern pattern_b(1, 1, home_pattern, remote_pattern);
    
    DBSize db_size{100, 10};

    // Both are TxnHomeRemoteRegionDataAccessPattern
    EXPECT_NO_THROW({
        ConflictProbability prob = ConflictProbEvaluator::Evaluate(pattern_a, pattern_b, db_size);
        EXPECT_DOUBLE_EQ(prob.prob_rw, 0.0);
        EXPECT_DOUBLE_EQ(prob.prob_wr, 0.0);
        EXPECT_DOUBLE_EQ(prob.prob_ww, 0.0);
    });
}

TEST(ConflictProbEvaluatorTest, ThrowsOnUnsupportedPatterns) {
    FixedUniformTxnRegionalDataAccessPattern home_pattern(1, 1);
    FixedUniformTxnRegionalDataAccessPattern remote_pattern(1, 0);
    
    TxnHomeRemoteRegionDataAccessPattern valid_pattern(1, 1, home_pattern, remote_pattern);
    DummyDataAccessPattern invalid_pattern;
    
    DBSize db_size{100, 10};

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

}

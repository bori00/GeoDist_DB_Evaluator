//
// Created by bori on 6/30/26.
//

#include <gtest/gtest.h>
#include "AbortRate.h"
#include <vector>
#include <stdexcept>

namespace performance {

TEST(AbortRateTest, ConstantAbortRateConstructionAndGetters) {
    AbortRate rate(0.15);
    EXPECT_TRUE(rate.IsConstant());
    EXPECT_DOUBLE_EQ(rate.GetConstantRate(), 0.15);
    
    // Check that any attempt yields the same constant rate
    EXPECT_DOUBLE_EQ(rate.GetRate(0), 0.15);
    EXPECT_DOUBLE_EQ(rate.GetRate(1), 0.15);
    EXPECT_DOUBLE_EQ(rate.GetRate(100), 0.15);

    // GetAttemptRates should throw logic_error
    EXPECT_THROW(rate.GetAttemptRates(), std::logic_error);
}

TEST(AbortRateTest, AttemptSpecificAbortRateConstructionAndGetters) {
    std::vector<double> attempt_rates = {0.1, 0.2, 0.4};
    AbortRate rate(attempt_rates);
    EXPECT_FALSE(rate.IsConstant());

    const auto& retrieved_rates = rate.GetAttemptRates();
    ASSERT_EQ(retrieved_rates.size(), 3);
    EXPECT_DOUBLE_EQ(retrieved_rates[0], 0.1);
    EXPECT_DOUBLE_EQ(retrieved_rates[1], 0.2);
    EXPECT_DOUBLE_EQ(retrieved_rates[2], 0.4);

    // GetRate on nth attempt (0-indexed)
    EXPECT_DOUBLE_EQ(rate.GetRate(0), 0.1);
    EXPECT_DOUBLE_EQ(rate.GetRate(1), 0.2);
    EXPECT_DOUBLE_EQ(rate.GetRate(2), 0.4);

    // GetRate beyond defined size (should return the last defined attempt's rate, i.e., 0.4)
    EXPECT_DOUBLE_EQ(rate.GetRate(3), 0.4);
    EXPECT_DOUBLE_EQ(rate.GetRate(100), 0.4);

    // GetConstantRate should throw logic_error
    EXPECT_THROW(rate.GetConstantRate(), std::logic_error);
}

TEST(AbortRateTest, InvalidValuesValidation) {
    // Constant rate out of range
    EXPECT_THROW(AbortRate(-0.1), std::invalid_argument);
    EXPECT_THROW(AbortRate(1.05), std::invalid_argument);

    // Empty vector
    EXPECT_THROW(AbortRate(std::vector<double>{}), std::invalid_argument);

    // Attempt rate element out of range
    EXPECT_THROW(AbortRate(std::vector<double>{0.1, -0.01, 0.3}), std::invalid_argument);
    EXPECT_THROW(AbortRate(std::vector<double>{0.1, 1.01, 0.3}), std::invalid_argument);
}

} // namespace performance

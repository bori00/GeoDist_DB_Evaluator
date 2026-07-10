//
// Created by bori on 6/30/26.
//

#pragma once

#include <vector>
#include <variant>
#include <stdexcept>

namespace performance {

class AbortRate {
public:
    /**
     * @brief Construct an AbortRate with a constant abort rate.
     * @param constant_rate The constant abort rate (must be between 0.0 and 1.0).
     */
    explicit AbortRate(double constant_rate)
        : rate_(constant_rate) {
        if (constant_rate < 0.0 || constant_rate > 1.0) {
            throw std::invalid_argument("Constant abort rate must be between 0.0 and 1.0");
        }
    }

    /**
     * @brief Construct an AbortRate with attempt-specific abort rates.
     * @param attempt_rates Vector of abort rates for successive attempts (must be non-empty and between 0.0 and 1.0).
     */
    explicit AbortRate(const std::vector<double>& attempt_rates)
        : rate_(attempt_rates) {
        if (attempt_rates.empty()) {
            throw std::invalid_argument("Attempt rates vector cannot be empty");
        }
        for (double r : attempt_rates) {
            if (r < 0.0 || r > 1.0) {
                throw std::invalid_argument("Attempt abort rate must be between 0.0 and 1.0");
            }
        }
    }

    /**
     * @brief Get the abort rate on the nth attempt (0-indexed).
     *        If the attempt index is beyond the defined rates vector, it falls back to the last defined attempt's rate.
     * @param attempt The 0-indexed attempt number (0 for 1st attempt, 1 for 2nd attempt, etc.).
     */
    double GetRate(size_t attempt) const {
        if (std::holds_alternative<double>(rate_)) {
            return std::get<double>(rate_);
        } else {
            const auto& rates = std::get<std::vector<double>>(rate_);
            if (attempt >= rates.size()) {
                return rates.back();
            }
            return rates[attempt];
        }
    }

    /**
     * @brief Check whether the abort rate is a constant value.
     */
    bool IsConstant() const {
        return std::holds_alternative<double>(rate_);
    }

    /**
     * @brief Get the constant abort rate value.
     * @throw std::logic_error if the abort rate is not constant.
     */
    double GetConstantRate() const {
        if (!IsConstant()) {
            throw std::logic_error("AbortRate does not contain a constant rate");
        }
        return std::get<double>(rate_);
    }

    /**
     * @brief Get the vector of attempt-specific abort rates.
     * @throw std::logic_error if the abort rate is constant.
     */
    const std::vector<double>& GetAttemptRates() const {
        if (IsConstant()) {
            throw std::logic_error("AbortRate contains a constant rate, not a vector of attempt rates");
        }
        return std::get<std::vector<double>>(rate_);
    }

private:
    std::variant<double, std::vector<double>> rate_;
};

} // namespace performance

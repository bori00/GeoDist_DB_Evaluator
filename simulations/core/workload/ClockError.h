#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <json/json.h>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include "simulations/core/workload/ValueAndProb.h"

// Cockroach's HLC clock error, in one of two forms.
//
// DISTRIBUTION -- the error is drawn independently per transaction from a discrete distribution.
// Right marginal, no time structure: every retry is a fresh draw, so a transaction that drew a bad
// clock can re-roll until it draws a good one.
//
//   "clock_error_ms_epsilon": { "type": "distribution", "values": [ ... ] }
//   "clock_error_ms_epsilon": [ { "value": -5.0, "prob": 0.5 }, { "value": 5.0, "prob": 0.5 } ]
//
// ORNSTEIN_UHLENBECK -- each region's error follows a mean-reverting random walk, so a real clock
// is still roughly the clock it was a moment ago and a retry inherits what it was trying to escape:
//
//     rho = exp(-dt / tau)
//     e  <- rho * e_prev + sqrt(1 - rho^2) * x        with  x ~ N(0, sigma)
//
//   "clock_error_ms_epsilon": {
//     "type": "ornstein_uhlenbeck",
//     "sigma_ms": 20.0,
//     "correlation_time_ms": 1000.0
//   }
//
// The weights are chosen so their SQUARES sum to one: given a zero-mean x, Var(e) equals Var(x)
// exactly, at every point in time and at every sampling rate. A plain moving average (weights
// summing to one) would instead shrink the error by a factor that depends on the transaction
// arrival rate, making a 1 tps and a 10000 tps workload run under measurably different clock errors
// from the same environment file. So sigma_ms is the standard deviation of the clock error itself,
// not the SDE's diffusion coefficient, and needs no conversion.
//
// correlation_time_ms is tau = 1/theta, the time over which a deviation decays by 1/e.
//
// The walk's per-region state lives here, so each Workload samples from its own copy.

namespace sim_core {

class ClockError {
public:
    enum class Kind { kDistribution, kOrnsteinUhlenbeck };

    ClockError() = default;

    /// Implicit on purpose: the distribution form is the original one, so existing callers read
    /// naturally.
    ClockError(ValueAndProbDistribution distribution)
        : kind_(Kind::kDistribution), distribution_(std::move(distribution)) {
        InitDistribution();
    }

    /// Lets a braced point list bind directly: a chain of two user-defined conversions would not.
    ClockError(std::initializer_list<ValueAndProb<double>> distribution)
        : ClockError(ValueAndProbDistribution(distribution)) {}

    static ClockError OrnsteinUhlenbeck(double sigma_ms, double correlation_time_ms) {
        if (sigma_ms < 0.0) {
            throw std::runtime_error("'sigma_ms' must not be negative");
        }
        if (correlation_time_ms < 0.0) {
            throw std::runtime_error("'correlation_time_ms' must not be negative");
        }
        ClockError out;
        out.kind_ = Kind::kOrnsteinUhlenbeck;
        out.sigma_ms_ = sigma_ms;
        out.correlation_time_ms_ = correlation_time_ms;
        out.gaussian_ = std::normal_distribution<double>(0.0, sigma_ms);
        return out;
    }

    /**
     * @brief Parses either form. A bare array is the distribution form; an object must say which.
     * @throws std::runtime_error if the shape, the type tag, or any field fails validation.
     */
    static ClockError FromJson(const Json::Value& value, const std::string& field_name,
                               const std::string& context) {
        if (value.isArray()) {
            return ClockError(ParseValueAndProbArray(value, field_name));
        }
        if (!value.isObject()) {
            throw std::runtime_error("Field '" + field_name + "' must be an array or an object in " +
                                     context);
        }
        if (!value.isMember("type") || !value["type"].isString()) {
            throw std::runtime_error("Field '" + field_name +
                                     "' given as an object must carry a string 'type' in " + context);
        }

        std::string type = value["type"].asString();
        if (type == "distribution") {
            if (!value.isMember("values")) {
                throw std::runtime_error("A 'distribution' " + field_name + " needs 'values' in " +
                                         context);
            }
            return ClockError(ParseValueAndProbArray(value["values"], field_name + ".values"));
        }
        if (type == "ornstein_uhlenbeck") {
            return OrnsteinUhlenbeck(RequiredNumber(value, "sigma_ms", field_name, context),
                                     RequiredNumber(value, "correlation_time_ms", field_name,
                                                    context));
        }
        throw std::runtime_error("Unknown '" + field_name + "' type '" + type + "' in " + context +
                                 " (expected \"distribution\" or \"ornstein_uhlenbeck\")");
    }

    /**
     * @brief Advances @p region_id's clock to @p now_ms and returns its error there.
     *
     * Draws exactly one variate from @p rng per call, in either form and whatever tau is, so a
     * degenerate distribution consumes the stream identically to an uncorrelated model.
     *
     * @param region_id Region whose clock is read -- the transaction's home region, since the
     *                  gateway there assigns the timestamp.
     * @throws std::invalid_argument if @p now_ms precedes this region's previous sample: dt < 0
     *         would make rho > 1 and the error diverge silently.
     * @throws std::runtime_error if this is an empty distribution.
     */
    double Sample(uint32_t region_id, double now_ms, std::mt19937& rng) const {
        double innovation = SampleInnovation(rng);

        RegionState& state = state_[region_id];
        if (!state.initialised) {
            // Start in the stationary distribution rather than at 0.
            state.initialised = true;
            state.error_ms = innovation;
        } else if (correlation_time_ms() <= 0.0) {
            state.error_ms = innovation;
        } else {
            double dt_ms = now_ms - state.last_time_ms;
            if (dt_ms < 0.0) {
                throw std::invalid_argument("ClockError sampled backwards in time");
            }
            double rho = std::exp(-dt_ms / correlation_time_ms());
            state.error_ms = rho * state.error_ms + std::sqrt(1.0 - rho * rho) * innovation;
        }
        state.last_time_ms = now_ms;
        return state.error_ms;
    }

    Kind kind() const { return kind_; }
    bool empty() const { return kind_ == Kind::kDistribution && distribution_.empty(); }

    /// Time constant of the walk. Zero for the distribution form, which has no memory at all.
    double correlation_time_ms() const {
        return kind_ == Kind::kOrnsteinUhlenbeck ? correlation_time_ms_ : 0.0;
    }
    double sigma_ms() const { return sigma_ms_; }

    /// @throws std::runtime_error if this is the OU form, which has no point masses.
    const ValueAndProbDistribution& distribution() const {
        if (kind_ != Kind::kDistribution) {
            throw std::runtime_error("Clock error is an Ornstein-Uhlenbeck process, "
                                     "not a distribution");
        }
        return distribution_;
    }

    /// One-line summary for the batch runner's startup banner.
    std::string Describe() const {
        if (kind_ == Kind::kOrnsteinUhlenbeck) {
            return "Ornstein-Uhlenbeck sigma " + std::to_string(sigma_ms_) + " ms, tau " +
                   std::to_string(correlation_time_ms_) + " ms";
        }
        return std::to_string(distribution_.size()) + " point(s)";
    }

private:
    struct RegionState {
        double last_time_ms{0.0};
        double error_ms{0.0};
        bool initialised{false};
    };

    static double RequiredNumber(const Json::Value& value, const std::string& key,
                                 const std::string& field_name, const std::string& context) {
        if (!value.isMember(key)) {
            throw std::runtime_error("An 'ornstein_uhlenbeck' " + field_name + " needs '" + key +
                                     "' in " + context);
        }
        if (!value[key].isNumeric()) {
            throw std::runtime_error("Field '" + key + "' of " + field_name +
                                     " must be numeric in " + context);
        }
        return value[key].asDouble();
    }

    double SampleInnovation(std::mt19937& rng) const {
        if (kind_ == Kind::kOrnsteinUhlenbeck) {
            return gaussian_(rng);
        }
        if (distribution_.empty()) {
            throw std::runtime_error("Clock error distribution is empty");
        }
        return distribution_[dist_(rng)].value;
    }

    void InitDistribution() {
        if (distribution_.empty()) return;
        std::vector<double> weights;
        weights.reserve(distribution_.size());
        for (const auto& entry : distribution_) {
            weights.push_back(entry.prob);
        }
        dist_ = std::discrete_distribution<size_t>(weights.begin(), weights.end());
    }

    Kind kind_{Kind::kDistribution};
    ValueAndProbDistribution distribution_;
    double sigma_ms_{0.0};
    double correlation_time_ms_{0.0};
    mutable std::discrete_distribution<size_t> dist_;
    mutable std::normal_distribution<double> gaussian_;
    mutable std::unordered_map<uint32_t, RegionState> state_;
};

}  // namespace sim_core

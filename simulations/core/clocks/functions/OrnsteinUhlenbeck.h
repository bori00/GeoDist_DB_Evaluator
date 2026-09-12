#pragma once

#include <cmath>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <memory>
#include <unordered_map>

#include "simulations/core/clocks/functions/TimeFunction.h"

// A mean-reverting random walk per region, so a value is still roughly what it was a moment ago:
//
//     rho = exp(-dt / tau)
//     v  <- rho * v_prev + sqrt(1 - rho^2) * x        with  x ~ N(0, sigma)
//
// The weights are chosen so their SQUARES sum to one: given a zero-mean x, Var(v) equals Var(x)
// exactly, at every point in time and at every sampling rate. A plain moving average (weights
// summing to one) would instead shrink the value by a factor that depends on how often it is read --
// for a clock error, on the transaction arrival rate. So sigma_ms is the standard deviation of the
// value itself, not the SDE's diffusion coefficient.
//
// correlation_time_ms is tau = 1/theta, the time over which a deviation decays by 1/e. Each region
// starts in the stationary distribution. The per-region state lives here, so every copy walks on its
// own.

namespace sim_core::functions {

class OrnsteinUhlenbeck : public TimeFunction {
public:
    OrnsteinUhlenbeck() = default;

    /// @throws std::runtime_error if sigma or tau is negative.
    OrnsteinUhlenbeck(double sigma_ms, double correlation_time_ms)
        : sigma_ms_(sigma_ms),
          correlation_time_ms_(correlation_time_ms),
          gaussian_(0.0, sigma_ms) {
        if (sigma_ms < 0.0) {
            throw std::runtime_error("'sigma_ms' must not be negative");
        }
        if (correlation_time_ms < 0.0) {
            throw std::runtime_error("'correlation_time_ms' must not be negative");
        }
    }

    /**
     * @brief Advances @p region_id's walk to @p now_ms and returns its value there.
     *
     * Draws exactly one variate from @p rng per call, whatever tau is.
     * @throws std::invalid_argument if tau > 0 and @p now_ms precedes this region's previous read:
     *         dt < 0 would make rho > 1 and the value diverge silently.
     */
    double ValueAt(uint32_t region_id, double now_ms, std::mt19937& rng) const override {
        double innovation = gaussian_(rng);

        RegionState& state = state_[region_id];
        if (!state.initialised) {
            state.initialised = true;
            state.value = innovation;
        } else if (correlation_time_ms_ <= 0.0) {
            state.value = innovation;
        } else {
            double dt_ms = now_ms - state.last_time_ms;
            if (dt_ms < 0.0) {
                throw std::invalid_argument("Ornstein-Uhlenbeck walk read backwards in time");
            }
            double rho = std::exp(-dt_ms / correlation_time_ms_);
            state.value = rho * state.value + std::sqrt(1.0 - rho * rho) * innovation;
        }
        state.last_time_ms = now_ms;
        return state.value;
    }

    double sigma_ms() const { return sigma_ms_; }
    double correlation_time_ms() const { return correlation_time_ms_; }

    std::unique_ptr<TimeFunction> Clone() const override {
        return std::make_unique<OrnsteinUhlenbeck>(*this);
    }

    std::string Describe() const override {
        return "Ornstein-Uhlenbeck sigma " + std::to_string(sigma_ms_) + " ms, tau " +
               std::to_string(correlation_time_ms_) + " ms";
    }

private:
    struct RegionState {
        double last_time_ms{0.0};
        double value{0.0};
        bool initialised{false};
    };

    double sigma_ms_{0.0};
    double correlation_time_ms_{0.0};
    mutable std::normal_distribution<double> gaussian_;
    mutable std::unordered_map<uint32_t, RegionState> state_;
};

}  // namespace sim_core::functions

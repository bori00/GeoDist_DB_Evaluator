#pragma once

#include <cstdint>
#include <random>
#include <stdexcept>

#include "simulations/core/clocks/Environment.h"

// A per-region clock read as (error, uncertainty) at a given true time.
//
// The error is a sawtooth (sim_core::functions::Sawtooth), a pure function of region and time. The
// uncertainty is a sawtooth or a distribution (sim_core::ClockFunction): a sawtooth is also a pure
// function of region and time, a distribution is drawn per reading from this clock's own RNG
// stream. ValidateClockErrorWithinUncertainty guarantees |error| <= uncertainty in both cases.
//
// Nothing here is monotone: a sync resets both, so Now() and Latest() can step back, as a real
// clock's can. Whoever needs timestamps that never go backwards enforces it itself.

namespace sim_core {

/// One region's clock, read at one true time.
struct ClockReading {
    double true_time_ms{0.0};
    double error_ms{0.0};        ///< reading minus true time
    double uncertainty_ms{0.0};  ///< advertised bound: |error_ms| <= uncertainty_ms

    double Now() const { return true_time_ms + error_ms; }
    /// How far Latest() runs ahead of true time.
    double LatestAheadMs() const { return error_ms + uncertainty_ms; }
    /// How far Earliest() runs ahead of true time (negative when it lags).
    double EarliestAheadMs() const { return error_ms - uncertainty_ms; }
    double Latest() const { return Now() + uncertainty_ms; }
    double Earliest() const { return Now() - uncertainty_ms; }
};

class SyncedClock {
public:
    /// @throws std::invalid_argument unless the error is a sawtooth.
    /// @throws std::runtime_error if the error could exceed the uncertainty.
    SyncedClock(const Environment& env, uint64_t seed)
        : uncertainty_(env.clock_uncertainty_ms_epsilon),
          error_(env.clock_error_ms_epsilon),
          rng_(static_cast<std::mt19937::result_type>(seed)) {
        if (error_.kind() != ClockFunction::Kind::kSawtooth) {
            throw std::invalid_argument("SyncedClock needs a sawtooth clock error");
        }
        ValidateClockErrorWithinUncertainty(uncertainty_, error_, "SyncedClock");
    }

    ClockReading At(uint32_t region_id, double true_time_ms) const {
        return ClockReading{true_time_ms, error_.GetValueAtTime(region_id, true_time_ms, rng_),
                            uncertainty_.GetValueAtTime(region_id, true_time_ms, rng_)};
    }

    const ClockFunction& uncertainty() const { return uncertainty_; }
    const ClockFunction& error() const { return error_; }

private:
    ClockFunction uncertainty_;
    ClockFunction error_;
    mutable std::mt19937 rng_;  ///< Draws nothing unless the uncertainty is a distribution.
};

}  // namespace sim_core

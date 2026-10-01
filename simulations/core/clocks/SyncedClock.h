#pragma once

#include <cstdint>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>

#include "simulations/core/clocks/Environment.h"

// A per-region clock read as (error, uncertainty) at a given true time.
//
// The error is a sawtooth (sim_core::functions::Sawtooth), a pure function of region and time. The
// uncertainty is a sawtooth or a distribution (sim_core::ClockFunction): a sawtooth is also a pure
// function of region and time, a distribution is drawn per reading from this clock's own RNG
// stream. ValidateClockErrorWithinUncertainty guarantees |error| <= uncertainty in both cases.
//
// A clock built UncertaintyOnly holds no error at all: only UncertaintyAt() and uncertainty() work,
// and anything that would read the error throws.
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
    /// Selects the constructor for a clock that is only ever asked for its uncertainty.
    struct UncertaintyOnly {};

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

    /// Ignores the environment's error, whatever its form: it is neither stored nor validated.
    SyncedClock(const Environment& env, uint64_t seed, UncertaintyOnly)
        : uncertainty_(env.clock_uncertainty_ms_epsilon),
          rng_(static_cast<std::mt19937::result_type>(seed)),
          uncertainty_only_(true) {}

    /// @throws std::logic_error on a clock built UncertaintyOnly.
    ClockReading At(uint32_t region_id, double true_time_ms) const {
        RequireError("At()");
        return ClockReading{true_time_ms, error_.GetValueAtTime(region_id, true_time_ms, rng_),
                            uncertainty_.GetValueAtTime(region_id, true_time_ms, rng_)};
    }

    /// The uncertainty alone, drawing nothing for the error.
    double UncertaintyAt(uint32_t region_id, double true_time_ms) const {
        return uncertainty_.GetValueAtTime(region_id, true_time_ms, rng_);
    }

    const ClockFunction& uncertainty() const { return uncertainty_; }
    /// @throws std::logic_error on a clock built UncertaintyOnly.
    const ClockFunction& error() const {
        RequireError("error()");
        return error_;
    }

    bool IsUncertaintyOnly() const { return uncertainty_only_; }

private:
    void RequireError(const char* what) const {
        if (uncertainty_only_) {
            throw std::logic_error(std::string("SyncedClock::") + what +
                                   " needs the clock error, but this clock was built UncertaintyOnly");
        }
    }

    ClockFunction uncertainty_;
    ClockFunction error_;  ///< Empty when uncertainty_only_.
    mutable std::mt19937 rng_;  ///< Draws nothing unless the uncertainty is a distribution.
    bool uncertainty_only_{false};
};

/// A SyncedClock over @p num_regions regions, shared by the simulators that read one.
/// @param simulator Names the caller in the error messages.
/// @throws std::invalid_argument unless both the error and the uncertainty are sawtooths, with
///         either no sync offsets or one per region.
inline std::shared_ptr<const SyncedClock> MakeSawtoothClock(const Environment& env, uint64_t seed,
                                                            uint32_t num_regions,
                                                            const std::string& simulator) {
    if (env.clock_uncertainty_ms_epsilon.kind() != ClockFunction::Kind::kSawtooth ||
        env.clock_error_ms_epsilon.kind() != ClockFunction::Kind::kSawtooth) {
        throw std::invalid_argument(simulator + " needs a 'sawtooth' clock_uncertainty_ms_epsilon and "
                                    "a 'sawtooth' clock_error_ms_epsilon");
    }
    const auto& offsets = env.clock_uncertainty_ms_epsilon.sawtooth().sync_offsets_ms();
    if (!offsets.empty() && offsets.size() != num_regions) {
        throw std::invalid_argument("'sync_offsets_ms' needs one entry per region (" +
                                    std::to_string(num_regions) + ")");
    }
    return std::make_shared<const SyncedClock>(env, seed);
}

}  // namespace sim_core

#pragma once

#include <algorithm>
#include <cmath>
#include <fstream>
#include <json/json.h>
#include <limits>
#include <stdexcept>
#include <string>

#include "simulations/core/clocks/ClockFunction.h"
#include "simulations/core/workload/ValueAndProb.h"

// The clock settings a simulation batch runs under, shared by Spanner (2PL), Cockroach and DSQL.
//
// These are properties of the environment, not of an individual workload, so they live in their
// own JSON file passed on the command line. That lets the same workload directory be evaluated
// under several clock settings without editing any workload.
//
// Every field is mandatory -- a clock-error study that silently defaulted one of them would
// report the wrong baseline. Both simulators parse the whole file even though each consumes
// only part of it, so one environment file describes a comparable run of either.
//
//   {
//     "clock_uncertainty_ms_epsilon": [ { "value": 0.0, "prob": 1.0 } ],   // or a sawtooth object
//     "clock_error_ms_epsilon":       [ { "value": 0.0, "prob": 1.0 } ],   // or an OU/sawtooth object
//     "clock_max_offset_ms": 500.0
//   }

namespace sim_core {

/**
 * @brief Checks that @p uncertainty can serve as one: a distribution or a sawtooth, and a sawtooth
 *        starts non-negative and never shrinks between syncs.
 * @throws std::runtime_error otherwise.
 */
inline void ValidateClockUncertainty(const ClockFunction& uncertainty, const std::string& context) {
    if (uncertainty.kind() == ClockFunction::Kind::kOrnsteinUhlenbeck) {
        throw std::runtime_error("A clock uncertainty is a distribution or a sawtooth in " + context);
    }
    if (uncertainty.kind() != ClockFunction::Kind::kSawtooth) return;
    const functions::Sawtooth& u = uncertainty.sawtooth();
    if (u.start_ms() < 0.0) {
        throw std::runtime_error("'base_epsilon_ms' must not be negative in " + context);
    }
    if (u.MinGainMs() < 0.0) {
        throw std::runtime_error("'max_epsilon_ms' must not be below 'base_epsilon_ms' in " +
                                 context);
    }
}

/**
 * @brief Checks that a sawtooth clock error can never exceed the clock uncertainty.
 *
 * Other error forms are Cockroach's, which never reads the uncertainty, so they are not checked.
 * @throws std::runtime_error if some time and region could see |error| > uncertainty.
 */
inline void ValidateClockErrorWithinUncertainty(const ClockFunction& uncertainty,
                                                const ClockFunction& error,
                                                const std::string& context) {
    if (error.kind() != ClockFunction::Kind::kSawtooth) return;
    const functions::Sawtooth& e = error.sawtooth();
    const double worst = e.MaxAbsValueMs();
    const std::string worst_fields =
        "|'sync_error_ms'| + 'max_drift_ms' + 'per_interval_jitter_ms'";

    if (uncertainty.kind() == ClockFunction::Kind::kSawtooth) {
        // Both restart at the same syncs, so |error| - uncertainty is convex over an interval and
        // peaks at one of its ends: at the sync, and just before the next one.
        const functions::Sawtooth& u = uncertainty.sawtooth();
        if (u.interval_ms() != e.interval_ms()) {
            throw std::runtime_error("A sawtooth clock error and a sawtooth clock uncertainty must "
                                     "share 'sync_interim_time_ms' in " + context);
        }
        if (u.sync_offsets_ms() != e.sync_offsets_ms()) {
            throw std::runtime_error("A sawtooth clock error and a sawtooth clock uncertainty must "
                                     "share 'sync_offsets_ms' in " + context);
        }
        if (std::abs(e.start_ms()) > u.start_ms()) {
            throw std::runtime_error("'sync_error_ms' exceeds 'base_epsilon_ms' in " + context);
        }
        // Tolerance: the sums are of decimal fractions, e.g. 0.56 + 0.14 > 0.7 in doubles.
        if (worst > u.start_ms() + u.MinGainMs() + 1e-9) {
            throw std::runtime_error(worst_fields + " exceeds 'max_epsilon_ms' in " + context);
        }
        return;
    }

    // A distribution's epsilon can take any of its values at any time.
    if (uncertainty.empty()) {
        throw std::runtime_error("A sawtooth clock error needs a clock uncertainty in " + context);
    }
    double smallest = std::numeric_limits<double>::infinity();
    for (const auto& entry : uncertainty.distribution()) {
        if (entry.prob > 0.0) smallest = std::min(smallest, entry.value);
    }
    if (worst > smallest) {
        throw std::runtime_error(worst_fields + " exceeds the smallest clock uncertainty in " +
                                 context);
    }
}

class Environment {
public:
    /// TrueTime uncertainty bound epsilon, in milliseconds. Consumed by Spanner (2PL) and DSQL.
    /// A distribution or a sawtooth -- see sim_core::ClockFunction.
    ClockFunction clock_uncertainty_ms_epsilon;
    /// Clock error, in milliseconds. Consumed by Cockroach (distribution or Ornstein-Uhlenbeck)
    /// and DSQL (sawtooth) -- see sim_core::ClockFunction.
    ClockFunction clock_error_ms_epsilon;
    /// Maximum clock offset bounding the uncertainty window, in milliseconds. Consumed by Cockroach.
    double clock_max_offset_ms{0.0};
    Environment() = default;

    /// @throws std::runtime_error if the uncertainty or the error fails validation.
    Environment(ClockFunction clock_uncertainty,
                ClockFunction clock_error,
                double max_offset_ms)
        : clock_uncertainty_ms_epsilon(std::move(clock_uncertainty)),
          clock_error_ms_epsilon(std::move(clock_error)),
          clock_max_offset_ms(max_offset_ms) {
        Validate("Environment");
    }

    /**
     * @brief Parses an environment out of an already-loaded JSON document.
     *
     * Accepts the fields at the root or nested under "environment", so an analytical-model
     * config.json can be reused as-is.
     *
     * @throws std::runtime_error if any field is missing or fails validation.
     */
    static Environment FromJson(const Json::Value& root, const std::string& context) {
        if (!root.isObject()) {
            throw std::runtime_error("Environment must be a JSON object in " + context);
        }
        if (root.isMember("environment") && root["environment"].isObject()) {
            return FromJson(root["environment"], context);
        }

        Environment env;
        if (root.isMember("clock_uncertainty_ms_epsilon")) {
            env.clock_uncertainty_ms_epsilon = ClockFunction::FromUncertaintyJson(
                root["clock_uncertainty_ms_epsilon"], "clock_uncertainty_ms_epsilon", context);
        } else if (root.isMember("kClockUncertaintyMsEpsilon")) {
            env.clock_uncertainty_ms_epsilon = ClockFunction::FromUncertaintyJson(
                root["kClockUncertaintyMsEpsilon"], "kClockUncertaintyMsEpsilon", context);
        } else {
            throw std::runtime_error(
                "Missing required field 'clock_uncertainty_ms_epsilon' in " + context);
        }
        if (root.isMember("clock_error_ms_epsilon")) {
            env.clock_error_ms_epsilon = ClockFunction::FromErrorJson(
                root["clock_error_ms_epsilon"], "clock_error_ms_epsilon", context);
        } else if (root.isMember("kClockErrorMsEpsilon")) {
            env.clock_error_ms_epsilon = ClockFunction::FromErrorJson(
                root["kClockErrorMsEpsilon"], "kClockErrorMsEpsilon", context);
        } else {
            throw std::runtime_error("Missing required field 'clock_error_ms_epsilon' in " + context);
        }
        env.Validate(context);

        if (!root.isMember("clock_max_offset_ms")) {
            throw std::runtime_error("Missing required field 'clock_max_offset_ms' in " + context);
        }
        if (!root["clock_max_offset_ms"].isNumeric()) {
            throw std::runtime_error("Field 'clock_max_offset_ms' must be numeric in " + context);
        }
        env.clock_max_offset_ms = root["clock_max_offset_ms"].asDouble();
        if (env.clock_max_offset_ms < 0.0) {
            throw std::runtime_error("Field 'clock_max_offset_ms' must not be negative in " + context);
        }

        return env;
    }

    /**
     * @brief Loads an environment from its own JSON file.
     * @throws std::runtime_error if the file is missing, unparseable, or fails validation.
     */
    static Environment LoadFromFile(const std::string& filepath) {
        std::ifstream file(filepath);
        if (!file.is_open()) {
            throw std::runtime_error("Could not open environment file: " + filepath);
        }
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        if (!Json::parseFromStream(builder, file, &root, &errs)) {
            throw std::runtime_error("Failed to parse environment JSON file '" + filepath + "': " + errs);
        }
        return FromJson(root, "environment file '" + filepath + "'");
    }

private:
    void Validate(const std::string& context) const {
        ValidateClockUncertainty(clock_uncertainty_ms_epsilon, context);
        ValidateClockErrorWithinUncertainty(clock_uncertainty_ms_epsilon, clock_error_ms_epsilon,
                                            context);
    }
};

}  // namespace sim_core

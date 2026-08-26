#pragma once

#include <fstream>
#include <json/json.h>
#include <stdexcept>
#include <string>

#include "simulations/core/workload/ClockUncertainty.h"
#include "simulations/core/workload/ValueAndProb.h"

// The clock settings a simulation batch runs under, shared by Spanner (2PL) and Cockroach.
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
//     "clock_error_ms_epsilon":       [ { "value": 0.0, "prob": 1.0 } ],
//     "clock_max_offset_ms": 500.0,
//     "clock_error_correlation_time_ms": 1000.0
//   }

namespace sim_core {

class Environment {
public:
    /// TrueTime uncertainty bound epsilon, in milliseconds. Consumed by Spanner (2PL).
    /// Either a discrete distribution or a sawtooth -- see sim_core::ClockUncertainty.
    ClockUncertainty clock_uncertainty_ms_epsilon;
    /// Per-transaction HLC clock error, in milliseconds. Consumed by Cockroach.
    ValueAndProbDistribution clock_error_ms_epsilon;
    /// Maximum clock offset bounding the uncertainty window, in milliseconds. Consumed by Cockroach.
    double clock_max_offset_ms{0.0};
    /// Time constant of the per-region clock error process, in milliseconds. Consumed by Cockroach.
    /// Two errors drawn in one region dt apart correlate by exp(-dt / this). 0 makes every draw
    /// independent. See sim_core::ClockErrorProcess.
    double clock_error_correlation_time_ms{0.0};

    Environment() = default;

    /// @param correlation_time_ms Defaulted for test ergonomics only; the JSON field is mandatory.
    Environment(ClockUncertainty clock_uncertainty,
                ValueAndProbDistribution clock_error,
                double max_offset_ms,
                double correlation_time_ms = 0.0)
        : clock_uncertainty_ms_epsilon(std::move(clock_uncertainty)),
          clock_error_ms_epsilon(std::move(clock_error)),
          clock_max_offset_ms(max_offset_ms),
          clock_error_correlation_time_ms(correlation_time_ms) {}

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
            env.clock_uncertainty_ms_epsilon = ClockUncertainty::FromJson(
                root["clock_uncertainty_ms_epsilon"], "clock_uncertainty_ms_epsilon", context);
        } else if (root.isMember("kClockUncertaintyMsEpsilon")) {
            env.clock_uncertainty_ms_epsilon = ClockUncertainty::FromJson(
                root["kClockUncertaintyMsEpsilon"], "kClockUncertaintyMsEpsilon", context);
        } else {
            throw std::runtime_error(
                "Missing required field 'clock_uncertainty_ms_epsilon' in " + context);
        }
        env.clock_error_ms_epsilon =
            ParseRequiredValueAndProbArray(root, "clock_error_ms_epsilon",
                                           "kClockErrorMsEpsilon", context);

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

        if (!root.isMember("clock_error_correlation_time_ms")) {
            throw std::runtime_error(
                "Missing required field 'clock_error_correlation_time_ms' in " + context);
        }
        if (!root["clock_error_correlation_time_ms"].isNumeric()) {
            throw std::runtime_error(
                "Field 'clock_error_correlation_time_ms' must be numeric in " + context);
        }
        env.clock_error_correlation_time_ms = root["clock_error_correlation_time_ms"].asDouble();
        if (env.clock_error_correlation_time_ms < 0.0) {
            throw std::runtime_error(
                "Field 'clock_error_correlation_time_ms' must not be negative in " + context);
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
};

}  // namespace sim_core

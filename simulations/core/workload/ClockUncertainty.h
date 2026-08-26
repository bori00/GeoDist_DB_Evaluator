#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <json/json.h>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

#include "simulations/core/workload/ValueAndProb.h"

// Spanner's TrueTime uncertainty bound epsilon, in one of two forms.
//
// DISTRIBUTION -- epsilon is drawn per transaction from a discrete distribution. Right marginal,
// no time structure: two transactions on one node at one instant can draw different bounds, which
// no single clock can produce.
//
//   "clock_uncertainty_ms_epsilon": [ { "value": 4.0, "prob": 1.0 } ]
//   "clock_uncertainty_ms_epsilon": { "type": "distribution", "values": [ ... ] }
//
// SAWTOOTH -- epsilon ramps linearly from base_epsilon_ms to max_epsilon_ms over each
// sync_interim_time_ms, then resets. This is the shape the Spanner paper reports (OSDI 2012, §3:
// "epsilon is typically a sawtooth function of time, varying from about 1 to 7 ms over each poll
// interval"), driven by worst-case drift accumulating between time-master polls. It is a pure
// function of region and time -- no randomness -- so one region's clock is shared by everything
// running on it at that moment.
//
//   "clock_uncertainty_ms_epsilon": {
//     "type": "sawtooth",
//     "base_epsilon_ms": 1.0,
//     "max_epsilon_ms": 7.0,
//     "sync_interim_time_ms": 1000.0
//   }
//
// Regions are given distinct phases within the interval, so their daemons do not poll in lockstep.

namespace sim_core {

class ClockUncertainty {
public:
    enum class Kind { kDistribution, kSawtooth };

    ClockUncertainty() = default;

    /// Implicit on purpose: the distribution form is the original one, and this keeps
    /// Environment{{...}, ...} and every existing caller reading naturally.
    ClockUncertainty(ValueAndProbDistribution distribution)
        : kind_(Kind::kDistribution), distribution_(std::move(distribution)) {
        InitDistribution();
    }

    /// Lets a braced point list bind directly: a chain of two user-defined conversions would not.
    ClockUncertainty(std::initializer_list<ValueAndProb<double>> distribution)
        : ClockUncertainty(ValueAndProbDistribution(distribution)) {}

    static ClockUncertainty Sawtooth(double base_epsilon_ms, double max_epsilon_ms,
                                     double sync_interim_time_ms) {
        if (base_epsilon_ms < 0.0) {
            throw std::runtime_error("'base_epsilon_ms' must not be negative");
        }
        if (max_epsilon_ms < base_epsilon_ms) {
            throw std::runtime_error("'max_epsilon_ms' must not be below 'base_epsilon_ms'");
        }
        if (sync_interim_time_ms <= 0.0) {
            throw std::runtime_error("'sync_interim_time_ms' must be positive");
        }
        ClockUncertainty out;
        out.kind_ = Kind::kSawtooth;
        out.base_epsilon_ms_ = base_epsilon_ms;
        out.max_epsilon_ms_ = max_epsilon_ms;
        out.sync_interim_time_ms_ = sync_interim_time_ms;
        return out;
    }

    /**
     * @brief Parses either form. A bare array is the distribution form; an object must say which.
     * @throws std::runtime_error if the shape, the type tag, or any field fails validation.
     */
    static ClockUncertainty FromJson(const Json::Value& value, const std::string& field_name,
                                     const std::string& context) {
        if (value.isArray()) {
            return ClockUncertainty(ParseValueAndProbArray(value, field_name));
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
            return ClockUncertainty(ParseValueAndProbArray(value["values"], field_name + ".values"));
        }
        if (type == "sawtooth") {
            return Sawtooth(RequiredNumber(value, "base_epsilon_ms", field_name, context),
                            RequiredNumber(value, "max_epsilon_ms", field_name, context),
                            RequiredNumber(value, "sync_interim_time_ms", field_name, context));
        }
        throw std::runtime_error("Unknown '" + field_name + "' type '" + type +
                                 "' in " + context + " (expected \"distribution\" or \"sawtooth\")");
    }

    /**
     * @brief The uncertainty bound in force in @p region_id at @p now_ms.
     *
     * The sawtooth form ignores @p rng entirely; the distribution form draws exactly one variate,
     * except for a single-point distribution, which costs no draw.
     */
    double EpsilonAt(uint32_t region_id, double now_ms, std::mt19937& rng) const {
        if (kind_ == Kind::kSawtooth) {
            double phase = PhaseOf(region_id) + now_ms;
            double position = std::fmod(phase, sync_interim_time_ms_);
            if (position < 0.0) position += sync_interim_time_ms_;
            return base_epsilon_ms_ +
                   (max_epsilon_ms_ - base_epsilon_ms_) * (position / sync_interim_time_ms_);
        }
        if (distribution_.empty()) {
            throw std::runtime_error("Clock uncertainty distribution is empty");
        }
        if (distribution_.size() == 1) {
            return distribution_[0].value;
        }
        return distribution_[dist_(rng)].value;
    }

    Kind kind() const { return kind_; }
    bool empty() const { return kind_ == Kind::kDistribution && distribution_.empty(); }

    /// @throws std::runtime_error if this is the sawtooth form, which has no point masses.
    const ValueAndProbDistribution& distribution() const {
        if (kind_ != Kind::kDistribution) {
            throw std::runtime_error("Clock uncertainty is a sawtooth, not a distribution");
        }
        return distribution_;
    }

    double base_epsilon_ms() const { return base_epsilon_ms_; }
    double max_epsilon_ms() const { return max_epsilon_ms_; }
    double sync_interim_time_ms() const { return sync_interim_time_ms_; }

    /// One-line summary for the batch runner's startup banner.
    std::string Describe() const {
        if (kind_ == Kind::kSawtooth) {
            return "sawtooth " + std::to_string(base_epsilon_ms_) + " -> " +
                   std::to_string(max_epsilon_ms_) + " ms over " +
                   std::to_string(sync_interim_time_ms_) + " ms";
        }
        return std::to_string(distribution_.size()) + " point(s)";
    }

private:
    static double RequiredNumber(const Json::Value& value, const std::string& key,
                                 const std::string& field_name, const std::string& context) {
        if (!value.isMember(key)) {
            throw std::runtime_error("A 'sawtooth' " + field_name + " needs '" + key + "' in " +
                                     context);
        }
        if (!value[key].isNumeric()) {
            throw std::runtime_error("Field '" + key + "' of " + field_name +
                                     " must be numeric in " + context);
        }
        return value[key].asDouble();
    }

    /// Spreads regions across the poll interval so their daemons do not resynchronise together.
    /// Deterministic, so a run stays reproducible without carrying a seed.
    double PhaseOf(uint32_t region_id) const {
        uint32_t h = region_id * 2654435761u;   // Knuth multiplicative hash
        h ^= h >> 16;
        return sync_interim_time_ms_ * (static_cast<double>(h) / 4294967296.0);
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
    double base_epsilon_ms_{0.0};
    double max_epsilon_ms_{0.0};
    double sync_interim_time_ms_{0.0};
    mutable std::discrete_distribution<size_t> dist_;
};

}  // namespace sim_core

#pragma once

#include <cstdint>
#include <initializer_list>
#include <json/json.h>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "simulations/core/clocks/functions/MarginalDistribution.h"
#include "simulations/core/clocks/functions/OrnsteinUhlenbeck.h"
#include "simulations/core/clocks/functions/Sawtooth.h"
#include "simulations/core/clocks/functions/TimeFunction.h"
#include "simulations/core/workload/ValueAndProb.h"

// A per-region clock quantity over time -- the clock's uncertainty bound epsilon, or its error --
// as one of three functions::TimeFunction implementations:
//
//   DISTRIBUTION        functions::MarginalDistribution: a fresh draw on every read.
//   ORNSTEIN_UHLENBECK  functions::OrnsteinUhlenbeck: a mean-reverting walk per region.
//   SAWTOOTH            functions::Sawtooth: restarts at every clock sync, ramps until the next.
//
// Uncertainty and error differ only in how they are written in an environment file, so each has its
// own parser; both yield this type. The rules an uncertainty must follow are checked by
// sim_core::Environment.
//
// clock_uncertainty_ms_epsilon -- a distribution or a sawtooth. The sawtooth ramps from
// base_epsilon_ms to max_epsilon_ms over each sync_interim_time_ms (start = base, gain = max - base),
// the shape the Spanner paper reports (OSDI 2012, §3: "epsilon is typically a sawtooth function of
// time, varying from about 1 to 7 ms over each poll interval").
//
//   [ { "value": 4.0, "prob": 1.0 } ]
//   { "type": "distribution", "values": [ ... ] }
//   { "type": "sawtooth", "base_epsilon_ms": 1.0, "max_epsilon_ms": 7.0,
//     "sync_interim_time_ms": 1000.0 }
//
// Either sawtooth may give "sync_offsets_ms", each region's first sync in [0, sync_interim_time_ms),
// one entry per region: region r syncs at sync_offsets_ms[r] + k * sync_interim_time_ms. Without
// it, each region gets a fixed pseudo-random offset. An error and an uncertainty must agree on it.
//
// clock_error_ms_epsilon -- a distribution, an Ornstein-Uhlenbeck walk or a sawtooth. The sawtooth
// restarts at sync_error_ms at every sync and drifts linearly. Each region drifts by a fixed amount
// per interval, with a magnitude in [min_drift_ms, max_drift_ms], positive for an odd region id and
// negative for an even one, varied by up to +-per_interval_jitter_ms per interval
// (start = sync_error, gain = 0).
//
//   [ { "value": -5.0, "prob": 0.5 }, { "value": 5.0, "prob": 0.5 } ]
//   { "type": "ornstein_uhlenbeck", "sigma_ms": 20.0, "correlation_time_ms": 1000.0 }
//   { "type": "sawtooth", "sync_interim_time_ms": 1000.0, "sync_error_ms": 0.1,
//     "min_drift_ms": 3.6, "max_drift_ms": 4.8, "per_interval_jitter_ms": 0.6 }

namespace sim_core {

class ClockFunction {
public:
    enum class Kind { kDistribution, kOrnsteinUhlenbeck, kSawtooth };

    /// An empty distribution: reading it throws.
    ClockFunction() : function_(std::make_unique<functions::MarginalDistribution>()) {}

    /// Implicit on purpose, so Environment({{...}}, {{...}}, ...) and braced lists read naturally.
    ClockFunction(ValueAndProbDistribution distribution)
        : function_(std::make_unique<functions::MarginalDistribution>(std::move(distribution))) {}
    ClockFunction(std::initializer_list<ValueAndProb<double>> distribution)
        : ClockFunction(ValueAndProbDistribution(distribution)) {}
    ClockFunction(functions::OrnsteinUhlenbeck walk)
        : function_(std::make_unique<functions::OrnsteinUhlenbeck>(std::move(walk))) {}
    ClockFunction(functions::Sawtooth sawtooth)
        : function_(std::make_unique<functions::Sawtooth>(std::move(sawtooth))) {}

    /// Copies are deep, so a copied walk evolves on its own. No move operations: a moved-from
    /// object would hold no function, so moves copy too.
    ClockFunction(const ClockFunction& other) : function_(other.function_->Clone()) {}
    ClockFunction& operator=(const ClockFunction& other) {
        if (this != &other) function_ = other.function_->Clone();
        return *this;
    }

    /// Parses a clock_uncertainty_ms_epsilon field: a distribution or a sawtooth.
    /// @throws std::runtime_error if the shape, the type tag, or any field fails validation.
    static ClockFunction FromUncertaintyJson(const Json::Value& value, const std::string& field_name,
                                             const std::string& context) {
        std::string type = FieldType(value, field_name, context);
        if (type == "distribution") return ClockFunction(Distribution(value, field_name, context));
        if (type == "sawtooth") {
            double base = RequiredNumber(value, "base_epsilon_ms", type, field_name, context);
            double max = RequiredNumber(value, "max_epsilon_ms", type, field_name, context);
            return functions::Sawtooth(
                RequiredNumber(value, "sync_interim_time_ms", type, field_name, context), base,
                max - base, 0.0, 0.0, 0.0, SyncOffsets(value, field_name, context));
        }
        ThrowUnknownType(type, field_name, context, "\"distribution\" or \"sawtooth\"");
    }

    /// Parses a clock_error_ms_epsilon field: a distribution, an Ornstein-Uhlenbeck walk or a
    /// sawtooth.
    /// @throws std::runtime_error if the shape, the type tag, or any field fails validation.
    static ClockFunction FromErrorJson(const Json::Value& value, const std::string& field_name,
                                       const std::string& context) {
        std::string type = FieldType(value, field_name, context);
        if (type == "distribution") return ClockFunction(Distribution(value, field_name, context));
        if (type == "ornstein_uhlenbeck") {
            return functions::OrnsteinUhlenbeck(
                RequiredNumber(value, "sigma_ms", type, field_name, context),
                RequiredNumber(value, "correlation_time_ms", type, field_name, context));
        }
        if (type == "sawtooth") {
            return functions::Sawtooth(
                RequiredNumber(value, "sync_interim_time_ms", type, field_name, context),
                RequiredNumber(value, "sync_error_ms", type, field_name, context), 0.0,
                RequiredNumber(value, "min_drift_ms", type, field_name, context),
                RequiredNumber(value, "max_drift_ms", type, field_name, context),
                RequiredNumber(value, "per_interval_jitter_ms", type, field_name, context),
                SyncOffsets(value, field_name, context));
        }
        ThrowUnknownType(type, field_name, context,
                         "\"distribution\", \"ornstein_uhlenbeck\" or \"sawtooth\"");
    }

    /**
     * @brief The value in @p region_id at @p now_ms.
     *
     * A distribution or a walk draws exactly one variate from @p rng; a sawtooth draws nothing.
     * @param region_id Region whose clock is read -- the transaction's home region.
     * @throws std::invalid_argument if a walk with memory is read before its previous reading.
     * @throws std::runtime_error if this is an empty distribution.
     */
    double GetValueAtTime(uint32_t region_id, double now_ms, std::mt19937& rng) const {
        return function_->ValueAt(region_id, now_ms, rng);
    }

    Kind kind() const {
        if (As<functions::OrnsteinUhlenbeck>() != nullptr) return Kind::kOrnsteinUhlenbeck;
        if (As<functions::Sawtooth>() != nullptr) return Kind::kSawtooth;
        return Kind::kDistribution;
    }
    bool empty() const {
        const auto* d = As<functions::MarginalDistribution>();
        return d != nullptr && d->empty();
    }

    /// @throws std::runtime_error unless this is the distribution form.
    const ValueAndProbDistribution& distribution() const {
        return Get<functions::MarginalDistribution>("a distribution").points();
    }
    /// @throws std::runtime_error unless this is the Ornstein-Uhlenbeck form.
    const functions::OrnsteinUhlenbeck& ornstein_uhlenbeck() const {
        return Get<functions::OrnsteinUhlenbeck>("an Ornstein-Uhlenbeck walk");
    }
    /// @throws std::runtime_error unless this is the sawtooth form.
    const functions::Sawtooth& sawtooth() const { return Get<functions::Sawtooth>("a sawtooth"); }

    /// One-line summary for the batch runner's startup banner.
    std::string Describe() const { return function_->Describe(); }

private:
    template <typename F>
    const F* As() const {
        return dynamic_cast<const F*>(function_.get());
    }

    template <typename F>
    const F& Get(const char* what) const {
        const F* f = As<F>();
        if (f == nullptr) {
            throw std::runtime_error(std::string("Clock function is not ") + what);
        }
        return *f;
    }

    /// "distribution" for a bare array, otherwise the object's "type".
    static std::string FieldType(const Json::Value& value, const std::string& field_name,
                                 const std::string& context) {
        if (value.isArray()) return "distribution";
        if (!value.isObject()) {
            throw std::runtime_error("Field '" + field_name + "' must be an array or an object in " +
                                     context);
        }
        if (!value.isMember("type") || !value["type"].isString()) {
            throw std::runtime_error("Field '" + field_name +
                                     "' given as an object must carry a string 'type' in " + context);
        }
        return value["type"].asString();
    }

    /// The points of a distribution-form field: the bare array, or the tagged object's "values".
    static ValueAndProbDistribution Distribution(const Json::Value& value,
                                                 const std::string& field_name,
                                                 const std::string& context) {
        if (value.isArray()) return ParseValueAndProbArray(value, field_name);
        if (!value.isMember("values")) {
            throw std::runtime_error("A 'distribution' " + field_name + " needs 'values' in " +
                                     context);
        }
        return ParseValueAndProbArray(value["values"], field_name + ".values");
    }

    static double RequiredNumber(const Json::Value& value, const std::string& key,
                                 const std::string& type, const std::string& field_name,
                                 const std::string& context) {
        if (!value.isMember(key)) {
            throw std::runtime_error("A '" + type + "' " + field_name + " needs '" + key + "' in " +
                                     context);
        }
        if (!value[key].isNumeric()) {
            throw std::runtime_error("Field '" + key + "' of " + field_name +
                                     " must be numeric in " + context);
        }
        return value[key].asDouble();
    }

    /// The optional "sync_offsets_ms" array of a sawtooth; empty when absent.
    static std::vector<double> SyncOffsets(const Json::Value& value, const std::string& field_name,
                                           const std::string& context) {
        std::vector<double> offsets;
        if (!value.isMember("sync_offsets_ms")) return offsets;
        const Json::Value& array = value["sync_offsets_ms"];
        if (!array.isArray() || array.empty()) {
            throw std::runtime_error("Field 'sync_offsets_ms' of " + field_name +
                                     " must be a non-empty array in " + context);
        }
        for (const auto& entry : array) {
            if (!entry.isNumeric()) {
                throw std::runtime_error("Field 'sync_offsets_ms' of " + field_name +
                                         " must hold numbers in " + context);
            }
            offsets.push_back(entry.asDouble());
        }
        return offsets;
    }

    [[noreturn]] static void ThrowUnknownType(const std::string& type, const std::string& field_name,
                                              const std::string& context,
                                              const std::string& expected) {
        throw std::runtime_error("Unknown '" + field_name + "' type '" + type + "' in " + context +
                                 " (expected " + expected + ")");
    }

    std::unique_ptr<functions::TimeFunction> function_;
};

}  // namespace sim_core

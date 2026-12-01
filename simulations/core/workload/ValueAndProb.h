#pragma once

#include <cmath>
#include <json/json.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// A discrete probability distribution read from a workload JSON, mirroring
// performance::ValueAndProb in the analytical model (analytical/src/performance/latency_and_abort/ValueAndProb.h)
// and the JSON shape its Environment::FromJson accepts:
//
//   "clock_uncertainty_ms_epsilon": [ { "value": 0.0, "prob": 1.0 }, ... ]
//
// Kept separate from the analytical model's copy so the simulators stay independent of analytical/src/.

namespace sim_core {

template <typename T>
struct ValueAndProb {
    T value;
    double prob;

    ValueAndProb(T v, double p) : value(std::move(v)), prob(p) {}

    bool operator<(const ValueAndProb& other) const { return value < other.value; }
    bool operator==(const ValueAndProb& other) const { return value == other.value && prob == other.prob; }
};

using ValueAndProbDistribution = std::vector<ValueAndProb<double>>;

/**
 * @brief Parses a { "value": x, "prob": p } array and checks that the probabilities sum to 1.
 * @param array_val The JSON array to parse.
 * @param field_name Field name, used in error messages.
 * @throws std::runtime_error if the array is not an array, is empty, has a malformed entry,
 *         carries a negative probability, or its probabilities do not sum to 1.0.
 */
inline ValueAndProbDistribution ParseValueAndProbArray(const Json::Value& array_val,
                                                       const std::string& field_name) {
    if (!array_val.isArray()) {
        throw std::runtime_error("Field '" + field_name + "' must be an array");
    }
    if (array_val.empty()) {
        throw std::runtime_error("Field '" + field_name + "' must not be empty");
    }

    ValueAndProbDistribution out;
    out.reserve(array_val.size());
    for (const auto& item : array_val) {
        if (!item.isObject() || !item.isMember("value") || !item.isMember("prob")) {
            throw std::runtime_error(
                "Each entry of '" + field_name + "' must be an object with 'value' and 'prob'");
        }
        if (!item["value"].isNumeric() || !item["prob"].isNumeric()) {
            throw std::runtime_error(
                "Fields 'value' and 'prob' in '" + field_name + "' must be numeric");
        }
        double prob = item["prob"].asDouble();
        if (prob < 0.0) {
            throw std::runtime_error("Field 'prob' in '" + field_name + "' must not be negative");
        }
        out.emplace_back(item["value"].asDouble(), prob);
    }

    double prob_sum = 0.0;
    for (const auto& entry : out) {
        prob_sum += entry.prob;
    }
    if (std::abs(prob_sum - 1.0) > 1e-6) {
        throw std::runtime_error("Probabilities in '" + field_name + "' must sum up to 1.0");
    }

    return out;
}

/**
 * @brief Parses a mandatory value/prob distribution from @p root, accepting either spelling.
 * @param root Object to read from.
 * @param field_name Primary (snake_case) field name.
 * @param alias_field_name Alternative field name, matching the analytical model's kCamelCase keys.
 * @param context Description of @p root, used in the "missing field" error message.
 * @throws std::runtime_error if neither field is present, or the array fails validation.
 */
inline ValueAndProbDistribution ParseRequiredValueAndProbArray(const Json::Value& root,
                                                               const std::string& field_name,
                                                               const std::string& alias_field_name,
                                                               const std::string& context) {
    if (root.isMember(field_name)) {
        return ParseValueAndProbArray(root[field_name], field_name);
    }
    if (root.isMember(alias_field_name)) {
        return ParseValueAndProbArray(root[alias_field_name], alias_field_name);
    }
    throw std::runtime_error("Missing required field '" + field_name + "' in " + context);
}

}  // namespace sim_core

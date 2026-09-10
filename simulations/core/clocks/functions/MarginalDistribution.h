#pragma once

#include <cstdint>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "simulations/core/clocks/functions/TimeFunction.h"
#include "simulations/core/workload/ValueAndProb.h"

// A value drawn afresh from a discrete distribution on every read. Right marginal, no time
// structure: two reads of one region at one instant can differ, which no single clock can produce.
//
// Every read draws exactly one variate, even from a one-point distribution, so a degenerate
// distribution consumes the stream exactly like a real one.

namespace sim_core::functions {

class MarginalDistribution : public TimeFunction {
public:
    MarginalDistribution() = default;

    explicit MarginalDistribution(ValueAndProbDistribution points) : points_(std::move(points)) {
        if (points_.empty()) return;
        std::vector<double> weights;
        weights.reserve(points_.size());
        for (const auto& entry : points_) {
            weights.push_back(entry.prob);
        }
        dist_ = std::discrete_distribution<size_t>(weights.begin(), weights.end());
    }

    /// Draws one variate from @p rng; @p region_id and @p now_ms are ignored.
    /// @throws std::runtime_error if the distribution is empty.
    double ValueAt(uint32_t /*region_id*/, double /*now_ms*/, std::mt19937& rng) const override {
        if (points_.empty()) {
            throw std::runtime_error("Distribution is empty");
        }
        return points_[dist_(rng)].value;
    }

    const ValueAndProbDistribution& points() const { return points_; }
    bool empty() const { return points_.empty(); }

    std::string Describe() const override { return std::to_string(points_.size()) + " point(s)"; }

    std::unique_ptr<TimeFunction> Clone() const override {
        return std::make_unique<MarginalDistribution>(*this);
    }

private:
    ValueAndProbDistribution points_;
    mutable std::discrete_distribution<size_t> dist_;
};

}  // namespace sim_core::functions

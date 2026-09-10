#pragma once

#include <cstdint>
#include <memory>
#include <random>
#include <string>

// A per-region quantity over time, read one (region, time) at a time.

namespace sim_core::functions {

class TimeFunction {
public:
    virtual ~TimeFunction() = default;

    /// The value in @p region_id at @p now_ms, drawing from @p rng if the function is random.
    virtual double ValueAt(uint32_t region_id, double now_ms, std::mt19937& rng) const = 0;

    /// One-line summary for the batch runner's startup banner.
    virtual std::string Describe() const = 0;

    /// A deep copy, state included: every copy of a stateful function evolves on its own.
    virtual std::unique_ptr<TimeFunction> Clone() const = 0;
};

}  // namespace sim_core::functions

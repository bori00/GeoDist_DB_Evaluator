#pragma once

#include <chrono>
#include <cstdint>

namespace sim_core {

/// Wall-clock limit on one simulation run. A run past it ends as SIMULATION_STOPPED.
class WallClockBudget {
public:
    static constexpr double kMaxWallClockSeconds = 5.0 * 3600.0;

    WallClockBudget() : start_(std::chrono::steady_clock::now()) {}

    /// Called once per event; reads the clock only every kCheckEvery calls.
    bool Exceeded() {
        if (++calls_ % kCheckEvery != 0) return false;
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start_;
        return elapsed.count() > kMaxWallClockSeconds;
    }

private:
    static constexpr uint64_t kCheckEvery = 4096;
    std::chrono::steady_clock::time_point start_;
    uint64_t calls_{0};
};

}  // namespace sim_core

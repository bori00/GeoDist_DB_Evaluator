#pragma once

#include <string>

// Terminal status of a simulation run.
//
// Previously declared three times with identical bodies but different prefixes:
// DSQLSimulationStatus, SSISimulationStatus and SunstormSimulationStatus. The
// enumerator order below matches all three, so the underlying integer values are
// unchanged.
//
// 2PL and Cockroach do not use this enum: they carry `is_converged` / `is_saturated`
// booleans through SimulationResult and format the string at the CSV boundary.
// Unifying that is deliberately left to a later phase.

namespace sim_core {

enum class SimulationStatus {
    NOT_CONVERGED,   ///< Ran to the maximum duration without converging or saturating
    CONVERGED,       ///< Abort rates stabilized with no increasing trend over the stability window
    ABORT_SATURATED, ///< 1st-attempt abort rate exceeded the saturation threshold for a category
    /// Committed throughput settled below the requested rate: short of it over a full
    /// window, no longer rising, and only once the run had already delivered one
    /// window's worth of transactions in total.
    /// Appended last so the existing enumerators keep their integer values.
    THROUGHPUT_UNFULFILLED,
    /// Ran past the wall-clock budget (WallClockBudget.h) without reaching any other verdict.
    SIMULATION_STOPPED,
    /// The process was killed while simulating it, e.g. out of memory. Written by the batch runner.
    SIMULATION_KILLED
};

inline std::string SimulationStatusToString(SimulationStatus status) {
    switch (status) {
        case SimulationStatus::CONVERGED:
            return "CONVERGED";
        case SimulationStatus::ABORT_SATURATED:
            return "ABORT_SATURATED";
        case SimulationStatus::THROUGHPUT_UNFULFILLED:
            return "THROUGHPUT_UNFULFILLED";
        case SimulationStatus::SIMULATION_STOPPED:
            return "SIMULATION_STOPPED";
        case SimulationStatus::SIMULATION_KILLED:
            return "SIMULATION_KILLED";
        case SimulationStatus::NOT_CONVERGED:
        default:
            return "NOT_CONVERGED";
    }
}

}  // namespace sim_core

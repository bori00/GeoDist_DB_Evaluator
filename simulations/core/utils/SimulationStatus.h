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
    ABORT_SATURATED  ///< 1st-attempt abort rate exceeded the saturation threshold for a category
};

inline std::string SimulationStatusToString(SimulationStatus status) {
    switch (status) {
        case SimulationStatus::CONVERGED:
            return "CONVERGED";
        case SimulationStatus::ABORT_SATURATED:
            return "ABORT_SATURATED";
        case SimulationStatus::NOT_CONVERGED:
        default:
            return "NOT_CONVERGED";
    }
}

}  // namespace sim_core

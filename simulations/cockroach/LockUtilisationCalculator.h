#pragma once

#include "Workload.h"
#include "simulations/core/lock/LockUtilisationCalculator.h"

// The calculation is shared with the other Family A simulator; see
// sim_core/lock/LockUtilisationCalculator.h.
using LockUtilisationResult = sim_core::LockUtilisationResult;
using LockUtilisationCalculator = sim_core::LockUtilisationCalculator<Workload>;

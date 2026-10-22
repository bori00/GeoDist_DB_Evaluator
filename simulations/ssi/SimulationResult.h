#pragma once

#include "TxnCategory.h"
#include "simulations/core/result/SimulationResult.h"

// The result model is shared with the other transaction-list simulators; only the TxnCategory
// type differs. See sim_core/result/SimulationResult.h.
using CategoryAnalysisResult = sim_core::CategoryAnalysisResult<TxnCategory>;
using SimulationResult = sim_core::SimulationResult<TxnCategory>;

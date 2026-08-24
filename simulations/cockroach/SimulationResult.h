#pragma once

#include "TxnCategory.h"
#include "simulations/core/utils/DataPoint.h"
#include "simulations/core/utils/TrendAnalysis.h"
#include "simulations/core/result/SimulationResult.h"

// Simulator.h uses these unqualified; keep the declarations the old
// SimulationResult.h provided.
using sim_core::DataPoint;
using sim_core::aggregate_into_time_buckets;
using sim_core::is_significantly_increasing_time_aware;

// The result model is shared with 2pl_simulator; only the TxnCategory type
// differs. See sim_core/result/SimulationResult.h.
using CategoryAnalysisResult = sim_core::CategoryAnalysisResult<TxnCategory>;
using SimulationResult = sim_core::SimulationResult<TxnCategory>;
using sim_core::kPlotBucketSizeMs;

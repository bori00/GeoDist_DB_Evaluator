#pragma once

// Shared with the other simulators; see sim_core/workload/TxnTableDataAccessPattern.h.
// DSQL spells the names with a DSQL prefix, so they are aliased here.
#include "sim_core/workload/TxnTableDataAccessPattern.h"

using DSQLTxnTableDataAccessPattern = TxnTableDataAccessPattern;
using DSQLGlobalTxnTableDataAccessPattern = GlobalTxnTableDataAccessPattern;
using DSQLRegionAccessPattern = RegionAccessPattern;
using DSQLRegionalTxnTableDataAccessPattern = RegionalTxnTableDataAccessPattern;

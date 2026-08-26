# Cockroach max-clock-offset sweep.
#
# Configuration only -- no logic. This file is sourced by simulation_evals.sh, which then runs
# these entries exactly like the ones declared inline there. Because it is sourced, it may use
# SCRIPT_DIR and the *_BIN variables defined by that script.
#
# Every environment here holds the clock error and uncertainty at zero and varies only
# clock_max_offset_ms, so the sweep isolates the cost of the uncertainty window itself. Each row
# reads its environment from, and writes its results into, that offset's subfolder, so the runs
# sit side by side under one workload set.
#
# Row format, matching EVALUATIONS:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir

_CR_MRR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
_CR_SRR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"

for _offset in 0 10 100 500 1000; do
    EVALUATIONS+=(
        "Cockroach MRR offset ${_offset}ms|$COCKROACH_BIN|$_CR_MRR|$_CR_MRR/max_offset_${_offset}ms/environment.json|$_CR_MRR/max_offset_${_offset}ms"
        "Cockroach SRR offset ${_offset}ms|$COCKROACH_BIN|$_CR_SRR|$_CR_SRR/max_offset_${_offset}ms/environment.json|$_CR_SRR/max_offset_${_offset}ms"
    )
done
unset _offset _CR_MRR _CR_SRR

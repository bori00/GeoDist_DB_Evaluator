# Clock pattern sweep for the clock-sensitive simulators.
#
# Configuration only -- no logic. This file is sourced by simulation_evals.sh, which then runs
# these entries exactly like the ones declared inline there. Because it is sourced, it may use
# SCRIPT_DIR and the *_BIN variables defined by that script.
#
# Patterns 1..3 hold the 20/60/20 shape and scale the clock uncertainty, with the clock error
# mirrored about zero. Patterns 1_2..3_2 are their time-correlated counterparts: the same mean and
# range, but epsilon as a sawtooth between polls and the clock error as an Ornstein-Uhlenbeck walk
# per region. Matched first-order magnitude, different time structure -- so N vs N_2 isolates the
# effect of correlation.
#
# Each is defined once in environment_clock_pattern_<id>.json at the repo root and copied into each
# set's clock_pattern_<id>/ subfolder, which supplies the environment and receives the results --
# so one workload set can be compared across patterns.
#
# Spanner consumes clock_uncertainty_ms_epsilon (commit wait); Cockroach consumes
# clock_error_ms_epsilon and clock_max_offset_ms (uncertainty restarts).
#
# Row format, matching EVALUATIONS:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir

_SP_MRR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_MRR"
_SP_SRR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_SRR"
_SP_SR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"
# Spanner_allow_late_wound: the _allow_late_wound copies (allow_wound_after_prepare = true).
_LW="_allow_late_wound"
_CR_MRR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
_CR_SRR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"

for _pattern in 1 2 3 1_2 2_2 3_2; do
    _sub="clock_pattern_${_pattern}"
    EVALUATIONS+=(
        "Spanner MRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_MRR|$_SP_MRR/$_sub/environment.json|$_SP_MRR/$_sub"
        "Spanner SRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_SRR|$_SP_SRR/$_sub/environment.json|$_SP_SRR/$_sub"
        "Spanner SingleRegion MRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_SR|$_SP_SR/$_sub/environment.json|$_SP_SR/$_sub"
        "Spanner_allow_late_wound MRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_MRR$_LW|$_SP_MRR$_LW/$_sub/environment.json|$_SP_MRR$_LW/$_sub"
        "Spanner_allow_late_wound SRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_SRR$_LW|$_SP_SRR$_LW/$_sub/environment.json|$_SP_SRR$_LW/$_sub"
        "Spanner_allow_late_wound SingleRegion MRR clock pattern ${_pattern//_/.}|$SPANNER_BIN|$_SP_SR$_LW|$_SP_SR$_LW/$_sub/environment.json|$_SP_SR$_LW/$_sub"
        "Cockroach MRR clock pattern ${_pattern//_/.}|$COCKROACH_BIN|$_CR_MRR|$_CR_MRR/$_sub/environment.json|$_CR_MRR/$_sub"
        "Cockroach SRR clock pattern ${_pattern//_/.}|$COCKROACH_BIN|$_CR_SRR|$_CR_SRR/$_sub/environment.json|$_CR_SRR/$_sub"
    )
done
unset _pattern _sub _LW _SP_MRR _SP_SRR _SP_SR _CR_MRR _CR_SRR

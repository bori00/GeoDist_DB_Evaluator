# WRTT sweep across every simulator.
#
# Configuration only -- no logic. This file is sourced by simulation_evals.sh, which then runs
# these entries exactly like the ones declared inline there.
#
# Each simulator's workloads were regenerated per WRTT by workloads/generate_simulator_workloads.sh,
# so a WRTT is a whole workload set (<name>_WRTT<value>ms) rather than a flag: the round-trip time
# is baked into the phase latencies the analytical model produced and into the workloads themselves.
#
# Coverage is what each simulator actually has. DSQL is modelled multi-region only, SSI and
# Sunstorm single-region only, so there is no SRR/MRR pair to run for them -- the sweep covers both
# where both exist rather than inventing sets that do not.
#
# Clock settings apply to Spanner and Cockroach alone. Only two of the six patterns are swept:
# no_clock_error as the baseline and clock_pattern_3_2 as the largest time-correlated one, which
# brackets the effect without multiplying the run count by six.
#
# Those same rows also pass --export-waiting-queue-stats, so each writes the per-lock wait depth
# over time to <results dir>/plots/<workload>_waiting_queue.{csv,png}. WRTT changes how long a
# transaction holds what it holds, so queue depth is the quantity this sweep is really about.
# The remaining simulators do not take the flag -- and now reject unknown options rather than
# ignoring them -- so their rows are left alone.
#
# Row format, matching EVALUATIONS:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir | ExtraArgs

_WRTT_VALUES="10 50 100 150 200"
_WRTT_CLOCK_PATTERNS="no_clock_error clock_pattern_3_2"

# "<label>|<binary>|<parent>/<set base name>" for the clock-sensitive simulators. Each gets one
# row per clock pattern, writing into that pattern's subdirectory.
_WRTT_CLOCK_SETS="
Spanner MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR
Spanner SRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_SRR
Spanner SingleRegion MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner
Cockroach MRR|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR
Cockroach SRR|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR
"

# The simulators that take no environment file: their results land in the set directory itself.
_WRTT_PLAIN_SETS="
DSQL MRR|$DSQL_BIN|simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR
SingleRegion_SSI 1Attempt|$SINGLEREGION_SSI_BIN|simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt
SingleRegion_SSI 3Attempts|$SINGLEREGION_SSI_BIN|simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts
Sunstorm SRR|$SUNSTORM_BIN|simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR
"

for _wrtt in $_WRTT_VALUES; do
    while IFS="|" read -r _label _bin _set; do
        [ -n "$_label" ] || continue
        _dir="$SCRIPT_DIR/${_set}_WRTT${_wrtt}ms"
        for _pattern in $_WRTT_CLOCK_PATTERNS; do
            # "clock_pattern_3_2" reads as "clock pattern 3.2" in the name, matching the other sets.
            case "$_pattern" in
                no_clock_error) _pattern_label="no clock error" ;;
                *)              _pattern_label="clock pattern ${_pattern#clock_pattern_}"
                                _pattern_label="${_pattern_label//_/.}" ;;
            esac
            EVALUATIONS+=(
                "${_label} WRTT${_wrtt}ms ${_pattern_label}|$_bin|$_dir|$_dir/$_pattern/environment.json|$_dir/$_pattern|--export-waiting-queue-stats"
            )
        done
    done <<< "$_WRTT_CLOCK_SETS"

    while IFS="|" read -r _label _bin _set; do
        [ -n "$_label" ] || continue
        _dir="$SCRIPT_DIR/${_set}_WRTT${_wrtt}ms"
        EVALUATIONS+=("${_label} WRTT${_wrtt}ms|$_bin|$_dir||")
    done <<< "$_WRTT_PLAIN_SETS"
done

unset _wrtt _label _bin _set _dir _pattern _pattern_label
unset _WRTT_VALUES _WRTT_CLOCK_PATTERNS _WRTT_CLOCK_SETS _WRTT_PLAIN_SETS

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
# Clock settings apply to Spanner, Cockroach and DSQL. For Spanner and Cockroach only two of the
# six patterns are swept: no_clock_error as the baseline and clock_pattern_3_2 as the largest
# time-correlated one, which brackets the effect without multiplying the run count by six. DSQL
# needs sawtooth clocks, so it has its own patterns: no_clock_error and clock_pattern_1..3, whose
# uncertainty matches Spanner's clock_pattern_<x>_2, each in two sync schedules: _shifted_sync
# (regions sync 333 ms apart) and _in_sync (all regions sync together). DSQL sweeps only
# no_clock_error across WRTTs; its six clock patterns run at WRTT 100 ms alone, and therefore
# without pruning.
#
# The Spanner and Cockroach rows also pass --export-waiting-queue-stats, so each writes the
# per-lock wait depth over time to <results dir>/plots/<workload>_waiting_queue.{csv,png}. WRTT
# changes how long a transaction holds what it holds, so queue depth is the quantity this sweep is
# really about. DSQL holds no locks, and the remaining simulators do not take the flag -- and now
# reject unknown options rather than ignoring them -- so their rows are left alone.
#
# Every row past the lowest WRTT also points --lower-difficulty-status at the next WRTT down, for
# the same set and the same clock pattern. A longer round trip holds every lock for longer, so it
# cannot rescue a workload that already saturated at a shorter one -- and confirming that by
# simulation is exactly what takes hours on the most contended workloads. That file has to exist,
# so simulation_evals.sh schedules on the flag itself: a row waits for the one run whose results
# directory holds the file it names, and starts the moment that run finishes. Nothing waits for a
# whole WRTT, and the lowest WRTT -- which sets no flag -- waits for nothing at all.
#
# Row format, matching EVALUATIONS:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir | ExtraArgs

# Ascending: each entry's predecessor is the easier run it may prune from.
_WRTT_VALUES="10 50 100 150 200"
_WRTT_CLOCK_PATTERNS="no_clock_error clock_pattern_3_2"

# "<label>|<binary>|<parent>/<set base name>|<clock patterns>|<extra args>|<dir suffix>" for the
# clock-sensitive simulators. Each gets one row per clock pattern, writing into that pattern's
# subdirectory. The suffix follows _WRTT<value>ms in the directory name; Spanner_allow_late_wound
# uses it for the _allow_late_wound copies (allow_wound_after_prepare = true).
_WRTT_QUEUE_STATS="--export-waiting-queue-stats"
_WRTT_CLOCK_SETS="
Spanner MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS
Spanner SRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_SRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS
Spanner SingleRegion MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS
Spanner_allow_late_wound MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS|_allow_late_wound
Spanner_allow_late_wound SRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_SRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS|_allow_late_wound
Spanner_allow_late_wound SingleRegion MRR|$SPANNER_BIN|simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS|_allow_late_wound
Cockroach MRR|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS
Cockroach SRR|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR|$_WRTT_CLOCK_PATTERNS|$_WRTT_QUEUE_STATS
DSQL MRR|$DSQL_BIN|simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR|no_clock_error|
"

# The simulators that take no environment file: their results land in the set directory itself.
# The fourth field is the status file each one writes -- Sunstorm names its own, the others use the
# common name -- which is what --lower-difficulty-status has to point at.
_WRTT_PLAIN_SETS="
SingleRegion_SSI 1Attempt|$SINGLEREGION_SSI_BIN|simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt|status_results.csv
SingleRegion_SSI 3Attempts|$SINGLEREGION_SSI_BIN|simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts|status_results.csv
Sunstorm SRR|$SUNSTORM_BIN|simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR|sunstorm_simulation_status.csv
"

# "clock_pattern_3_2" reads as "clock pattern 3.2" in the name, matching the other sets, and
# "clock_pattern_1_shifted_sync" as "clock pattern 1 shifted sync".
pattern_label() {
    case "$1" in
        no_clock_error) echo "no clock error" ;;
        *_sync)         local p="${1#clock_pattern_}"
                        echo "clock pattern ${p%%_*} ${p#*_}" | tr '_' ' ' ;;
        *)              local p="${1#clock_pattern_}"
                        echo "clock pattern ${p//_/.}" ;;
    esac
}

_prev_wrtt=""
for _wrtt in $_WRTT_VALUES; do
    while IFS="|" read -r _label _bin _set _patterns _set_extra _suffix; do
        [ -n "$_label" ] || continue
        _dir="$SCRIPT_DIR/${_set}_WRTT${_wrtt}ms${_suffix}"
        for _pattern in $_patterns; do
            _pattern_label="$(pattern_label "$_pattern")"
            _extra="$_set_extra"
            if [ -n "$_prev_wrtt" ]; then
                _extra="${_extra:+$_extra }--lower-difficulty-status $SCRIPT_DIR/${_set}_WRTT${_prev_wrtt}ms${_suffix}/$_pattern/status_results.csv"
            fi
            EVALUATIONS+=(
                "${_label} WRTT${_wrtt}ms ${_pattern_label}|$_bin|$_dir|$_dir/$_pattern/environment.json|$_dir/$_pattern|$_extra"
            )
        done
    done <<< "$_WRTT_CLOCK_SETS"

    while IFS="|" read -r _label _bin _set _status_csv; do
        [ -n "$_label" ] || continue
        _dir="$SCRIPT_DIR/${_set}_WRTT${_wrtt}ms"
        _extra=""
        if [ -n "$_prev_wrtt" ]; then
            _extra="--lower-difficulty-status $SCRIPT_DIR/${_set}_WRTT${_prev_wrtt}ms/$_status_csv"
        fi
        EVALUATIONS+=("${_label} WRTT${_wrtt}ms|$_bin|$_dir|||$_extra")
    done <<< "$_WRTT_PLAIN_SETS"

    _prev_wrtt="$_wrtt"
done

# DSQL's clock patterns, at WRTT 100 ms only: there are no lower-WRTT results to prune from.
_dir="$SCRIPT_DIR/simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR_WRTT100ms"
for _pattern in clock_pattern_1_shifted_sync clock_pattern_2_shifted_sync clock_pattern_3_shifted_sync \
                clock_pattern_1_in_sync clock_pattern_2_in_sync clock_pattern_3_in_sync; do
    EVALUATIONS+=(
        "DSQL MRR WRTT100ms $(pattern_label "$_pattern")|$DSQL_BIN|$_dir|$_dir/$_pattern/environment.json|$_dir/$_pattern|"
    )
done

unset -f pattern_label
unset _wrtt _prev_wrtt _label _bin _set _status_csv _dir _pattern _pattern_label _extra
unset _patterns _set_extra _suffix
unset _WRTT_VALUES _WRTT_CLOCK_PATTERNS _WRTT_QUEUE_STATS _WRTT_CLOCK_SETS _WRTT_PLAIN_SETS

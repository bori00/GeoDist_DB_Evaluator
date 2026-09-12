# Clock sample plots: a small, fast set whose only purpose is the per-region clock trace.
#
# Configuration only -- no logic. This file is sourced by simulation_evals.sh, which then runs
# these entries exactly like the ones declared inline there.
#
# Unlike the other sets, each directory here is self-contained: it holds its own environment.json
# next to the two workloads it evaluates, and receives the results in place. There is nothing to
# compare across patterns, so there is no shared workload root to hang subfolders off.
#
# Two workloads per directory -- 10 tps and 1000 tps at the same low contention -- because the
# sampling rate is what the plot is about. The clock process is a function of time, so the slow
# workload shows its shape and the fast one shows how densely a real run reads it.
#
# The four environments are the time-correlated patterns 1.2/2.2/3.2 (sawtooth epsilon,
# Ornstein-Uhlenbeck error) plus no_clock_error as the flat baseline. DSQL needs sawtooth clocks,
# so it has its own seven: no_clock_error and clock_pattern_1..3, whose uncertainty matches
# Spanner's clock_pattern_<x>_2, each with its regions syncing 333 ms apart (_shifted_sync) and
# together (_in_sync). Its plot stacks the uncertainty over the error.
#
# Every row passes --plot-clock-samples, which is what makes this set worth running: the batch
# runner then writes <dir>/plots/<workload>_clock_samples.{csv,png} alongside the usual outputs.
# The Spanner and Cockroach rows also pass --export-waiting-queue-stats, for
# <dir>/plots/<workload>_waiting_queue.{csv,png}; DSQL holds no locks.
#
# Note that a workload already present in the CSVs is skipped without simulating, so re-running
# this set for fresh plots needs --clean.
#
# Row format, matching EVALUATIONS:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir | ExtraArgs

_SP_PLOTS="$SCRIPT_DIR/simulations/2pl/CLOCK_SAMPLE_PLOTS"
_CR_PLOTS="$SCRIPT_DIR/simulations/cockroach/CLOCK_SAMPLE_PLOTS"
_DSQL_PLOTS="$SCRIPT_DIR/simulations/dsql/CLOCK_SAMPLE_PLOTS"

for _dir in clock_pattern_1_2 clock_pattern_2_2 clock_pattern_3_2 no_clock_error; do
    if [ "$_dir" = "no_clock_error" ]; then
        _label="no clock error"
    else
        _label="clock pattern ${_dir#clock_pattern_}"
        _label="${_label//_/.}"
    fi
    EVALUATIONS+=(
        "Spanner clock samples ${_label}|$SPANNER_BIN|$_SP_PLOTS/$_dir|$_SP_PLOTS/$_dir/environment.json|$_SP_PLOTS/$_dir|--plot-clock-samples --export-waiting-queue-stats"
        "Cockroach clock samples ${_label}|$COCKROACH_BIN|$_CR_PLOTS/$_dir|$_CR_PLOTS/$_dir/environment.json|$_CR_PLOTS/$_dir|--plot-clock-samples --export-waiting-queue-stats"
    )
done

for _dir in clock_pattern_1_shifted_sync clock_pattern_2_shifted_sync clock_pattern_3_shifted_sync \
            clock_pattern_1_in_sync clock_pattern_2_in_sync clock_pattern_3_in_sync no_clock_error; do
    if [ "$_dir" = "no_clock_error" ]; then
        _label="no clock error"
    else
        _label="clock pattern ${_dir#clock_pattern_}"
        _label="${_label/_/ }"
        _label="${_label//_/ }"
    fi
    EVALUATIONS+=(
        "DSQL clock samples ${_label}|$DSQL_BIN|$_DSQL_PLOTS/$_dir|$_DSQL_PLOTS/$_dir/environment.json|$_DSQL_PLOTS/$_dir|--plot-clock-samples"
    )
done
unset _dir _label _SP_PLOTS _CR_PLOTS _DSQL_PLOTS

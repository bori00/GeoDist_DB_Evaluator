#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EVALS_OUTPUT="$SCRIPT_DIR/simulation_evals.txt"

BUILD_DIR="$SCRIPT_DIR/build"
SPANNER_BIN="$BUILD_DIR/2pl_eval_batch"
COCKROACH_BIN="$BUILD_DIR/cockroach_eval_batch"
DSQL_BIN="$BUILD_DIR/dsql_eval_batch"
SUNSTORM_BIN="$BUILD_DIR/sunstorm_eval_batch"
SINGLEREGION_SSI_BIN="$BUILD_DIR/ssi_eval_batch"

# All targets that the evaluations below depend on. Every one of these must be
# rebuilt, otherwise a stale binary silently runs old simulation code.
BUILD_TARGETS=(2pl_eval_batch cockroach_eval_batch dsql_eval_batch ssi_eval_batch sunstorm_eval_batch)

DO_CLEAN=0
CLEAN_ONLY=0
LIST_ONLY=0
ONLY_FILTERS=()
# Evaluations to run at once. 1 = sequential, the historical behaviour.
JOBS=1

usage() {
    cat <<'EOF'
Usage: simulation_evals.sh [OPTIONS]

Builds all simulator batch binaries and runs the standard evaluation suite.

Options:
  -c, --clean       Delete previously generated result files in every evaluation
                    directory before running. Required for a true re-run: the
                    batch runners skip workloads that already have results, so
                    without this a second run silently skips everything.
      --clean-only  Delete the generated result files and exit without running.
  -o, --only PAT    Restrict cleaning and running to evaluations whose name
                    matches PAT (case-insensitive substring). Repeatable, and
                    accepts a comma-separated list. Without it, all run.
  -l, --list        List the evaluation names and exit.
  -j, --jobs N      Run N evaluations concurrently (default 1 = sequential).
                    Evaluations are independent, so this is safe; workloads
                    *inside* one evaluation stay sequential, because pruning
                    depends on the order they are evaluated in.
                    "-j 0" uses one job per CPU core.
  -h, --help        Show this message.

Examples:
  ./simulation_evals.sh --clean-only --only ssi        # clean just the two SSI evals
  ./simulation_evals.sh --clean --only "Spanner MRR"   # clean + re-run one eval
  ./simulation_evals.sh --only ssi,dsql                # run two, clean nothing
  ./simulation_evals.sh --clean --jobs 0               # full re-run, all cores

Reproducibility note: all simulators are seeded with kDefaultWorkloadSeed = 42,
so two clean runs must produce byte-identical CSVs. To verify:

  ./simulation_evals.sh --clean
  cp -r <eval_dir> /tmp/run1
  ./simulation_evals.sh --clean
  diff -r /tmp/run1 <eval_dir>
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -c|--clean)    DO_CLEAN=1 ;;
        --clean-only)  DO_CLEAN=1; CLEAN_ONLY=1 ;;
        -l|--list)     LIST_ONLY=1 ;;
        -o|--only)
            if [ -z "$2" ]; then echo "Error: --only needs a pattern"; exit 1; fi
            IFS=',' read -r -a _pats <<< "$2"
            for _p in "${_pats[@]}"; do
                [ -n "$_p" ] && ONLY_FILTERS+=("$_p")
            done
            shift ;;
        --only=*)
            IFS=',' read -r -a _pats <<< "${1#--only=}"
            for _p in "${_pats[@]}"; do
                [ -n "$_p" ] && ONLY_FILTERS+=("$_p")
            done ;;
        -j|--jobs)
            if [ -z "$2" ]; then echo "Error: --jobs needs a number"; exit 1; fi
            JOBS="$2"; shift ;;
        --jobs=*)      JOBS="${1#--jobs=}" ;;
        -h|--help)     usage; exit 0 ;;
        *)             echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
    esac
    shift
done

case "$JOBS" in
    ''|*[!0-9]*) echo "Error: --jobs needs a non-negative integer, got '$JOBS'"; exit 1 ;;
esac
[ "$JOBS" -eq 0 ] && JOBS="$(nproc)"

# Aggregate result files that gate the batch runners' skip logic: a workload is
# skipped when its name already appears in status_results.csv (and, for 2PL, in
# latency_results.csv, which also seeds the saturation pruning set). Removing
# these is both necessary and sufficient to force a full re-run.
#
# Per-workload artifacts (*_plot_data.csv, *_plot.png) are deliberately NOT
# removed: they are downstream outputs, rewritten unconditionally by every
# workload that actually runs, so deleting them would achieve nothing. Workload
# *.json inputs are never touched.
GENERATED_FILES=(
    abort_results.csv
    latency_results.csv
    status_results.csv
    throughput_results.csv
    stability_txns_results.csv
    stable_txn_counts.csv
    deadlock_results.csv
    sunstorm_simulation_abort_rates.csv
    sunstorm_simulation_status.csv
)

clean_eval_dir() {
    local dir="$1"
    local removed=0

    for f in "${GENERATED_FILES[@]}"; do
        if [ -f "$dir/$f" ]; then
            rm -f "$dir/$f"
            removed=$((removed + 1))
        fi
    done

    echo "  Cleaned $removed result file(s) in $dir"
}

# Define evaluations to run sequentially:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir | ExtraArgs
#
# ExtraArgs is optional and word-split, so it carries plain flags only -- no paths with spaces.
# It exists for diagnostics a normal run should not pay for, such as --plot-clock-samples.
#
# Spanner and Cockroach keep their workloads in the set's root folder and put one subfolder per
# clock pattern beneath it. That subfolder holds the environment file and receives the results,
# so the same workloads can be evaluated under several clock settings side by side. Adding a new
# pattern means adding its subfolder and a row here. The other simulators are not clock-sensitive:
# they take no environment file and write into their workload directory.
SPANNER_MRR_DIR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_MRR"
SPANNER_SRR_DIR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_SRR"
SPANNER_SR_MRR_DIR="$SCRIPT_DIR/simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"
COCKROACH_MRR_DIR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
COCKROACH_SRR_DIR="$SCRIPT_DIR/simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"

EVALUATIONS=(
    "Spanner SRR|$SPANNER_BIN|$SPANNER_SRR_DIR|$SPANNER_SRR_DIR/no_clock_error/environment.json|$SPANNER_SRR_DIR/no_clock_error"
    "Spanner MRR|$SPANNER_BIN|$SPANNER_MRR_DIR|$SPANNER_MRR_DIR/no_clock_error/environment.json|$SPANNER_MRR_DIR/no_clock_error"
    "Cockroach SRR|$COCKROACH_BIN|$COCKROACH_SRR_DIR|$COCKROACH_SRR_DIR/no_clock_error/environment.json|$COCKROACH_SRR_DIR/no_clock_error"
    "Cockroach MRR|$COCKROACH_BIN|$COCKROACH_MRR_DIR|$COCKROACH_MRR_DIR/no_clock_error/environment.json|$COCKROACH_MRR_DIR/no_clock_error"
    "DSQL MRR|$DSQL_BIN|$SCRIPT_DIR/simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR||"
    "Sunstorm SRR|$SUNSTORM_BIN|$SCRIPT_DIR/simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR||"
    "SingleRegion_SSI 1Attempt|$SINGLEREGION_SSI_BIN|$SCRIPT_DIR/simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt||"
    "SingleRegion_SSI 3Attempts|$SINGLEREGION_SSI_BIN|$SCRIPT_DIR/simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts||"
    "Spanner SingleRegion MRR|$SPANNER_BIN|$SPANNER_SR_MRR_DIR|$SPANNER_SR_MRR_DIR/no_clock_error/environment.json|$SPANNER_SR_MRR_DIR/no_clock_error"
)

# Additional evaluation sets live in eval_sets/*.sh, one file per sweep. Each is configuration
# only: it appends rows to EVALUATIONS in the format above and may use SCRIPT_DIR and the *_BIN
# variables defined here. Dropping a new file in that directory is enough to register its runs --
# they then work with --only, --list and --clean like any other entry.
if [ -d "$SCRIPT_DIR/eval_sets" ]; then
    for eval_set_file in "$SCRIPT_DIR"/eval_sets/*.sh; do
        [ -e "$eval_set_file" ] || continue
        # shellcheck source=/dev/null
        source "$eval_set_file"
    done
    unset eval_set_file
fi

if [ "$LIST_ONLY" -eq 1 ]; then
    echo "Available evaluations:"
    for eval_entry in "${EVALUATIONS[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        if [ "$eval_results_dir" = "$eval_dir" ]; then
            printf "  %-28s %s\n" "$eval_name" "${eval_dir#$SCRIPT_DIR/}"
        else
            # Sweeps share a workload directory and differ only in where results land, so show
            # the results directory too -- otherwise every row of a sweep reads identically.
            printf "  %-28s %s -> %s\n" "$eval_name" "${eval_dir#$SCRIPT_DIR/}" "${eval_results_dir#$SCRIPT_DIR/}"
        fi
    done
    exit 0
fi

# Apply --only. Matching is case-insensitive substring against the eval name, so
# "ssi" selects both SSI entries and "Spanner MRR" selects exactly one.
SELECTED=()
if [ "${#ONLY_FILTERS[@]}" -eq 0 ]; then
    SELECTED=("${EVALUATIONS[@]}")
else
    for eval_entry in "${EVALUATIONS[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        lname=$(printf '%s' "$eval_name" | tr '[:upper:]' '[:lower:]')
        for pat in "${ONLY_FILTERS[@]}"; do
            lpat=$(printf '%s' "$pat" | tr '[:upper:]' '[:lower:]')
            case "$lname" in
                *"$lpat"*) SELECTED+=("$eval_entry"); break ;;
            esac
        done
    done
    # A filter that matches nothing is a typo: fail rather than silently no-op.
    for pat in "${ONLY_FILTERS[@]}"; do
        lpat=$(printf '%s' "$pat" | tr '[:upper:]' '[:lower:]')
        matched=0
        for eval_entry in "${EVALUATIONS[@]}"; do
            IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
            : "${eval_results_dir:=$eval_dir}"
            lname=$(printf '%s' "$eval_name" | tr '[:upper:]' '[:lower:]')
            case "$lname" in *"$lpat"*) matched=1; break ;; esac
        done
        if [ "$matched" -eq 0 ]; then
            echo "Error: --only '$pat' matched no evaluation. Use --list to see the names."
            exit 1
        fi
    done
    echo "Selected ${#SELECTED[@]} of ${#EVALUATIONS[@]} evaluation(s):"
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        echo "  - $eval_name"
    done
    echo ""
fi

# Validate that every selected evaluation directory exists before doing any work,
# so a typo fails fast instead of halfway through a multi-hour run.
for eval_entry in "${SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
    : "${eval_results_dir:=$eval_dir}"
    if [ ! -d "$eval_dir" ]; then
        echo "Error: Workload directory for '$eval_name' does not exist: $eval_dir"
        exit 1
    fi
    if [ -n "$eval_env" ] && [ ! -f "$eval_env" ]; then
        echo "Error: Environment file for '$eval_name' does not exist: $eval_env"
        exit 1
    fi
done

# Optionally wipe previous results. The batch runners skip workloads that
# already have results, so this is required for a genuine re-run.
if [ "$DO_CLEAN" -eq 1 ]; then
    echo "============================================================"
    echo "Cleaning previously generated result files..."
    echo "============================================================"
    # Deduplicate directories: some binaries are used for several eval entries.
    CLEANED_DIRS=""
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        case " $CLEANED_DIRS " in
            *" $eval_results_dir "*) continue ;;
        esac
        CLEANED_DIRS="$CLEANED_DIRS $eval_results_dir"
        clean_eval_dir "$eval_results_dir"
    done
    echo ""

    if [ "$CLEAN_ONLY" -eq 1 ]; then
        echo "Clean-only requested; exiting without running evaluations."
        exit 0
    fi
fi

# Build every simulation binary before running
echo "============================================================"
echo "Building project binaries..."
echo "============================================================"
cmake -B "$BUILD_DIR" -S "$SCRIPT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --target "${BUILD_TARGETS[@]}" -j "$(nproc)"

for bin_entry in \
    "Spanner (2PL)|$SPANNER_BIN" \
    "Cockroach|$COCKROACH_BIN" \
    "DSQL|$DSQL_BIN" \
    "Sunstorm|$SUNSTORM_BIN" \
    "SingleRegion SSI|$SINGLEREGION_SSI_BIN"; do
    IFS="|" read -r bin_name bin_path <<< "$bin_entry"
    if [ ! -x "$bin_path" ]; then
        echo "Error: $bin_name simulator binary not found or not executable at $bin_path"
        exit 1
    fi
done
echo ""

# Initialize / clear evals.txt
echo "============================================================" > "$EVALS_OUTPUT"
echo "Evaluation Summary - $(date '+%Y-%m-%d %H:%M:%S')" >> "$EVALS_OUTPUT"
echo "============================================================" >> "$EVALS_OUTPUT"
echo "" >> "$EVALS_OUTPUT"

if [ "$JOBS" -gt 1 ]; then
    echo "Starting evaluation runs, $JOBS at a time..."
else
    echo "Starting sequential evaluation runs..."
fi
echo "Results will be summarized in $EVALS_OUTPUT"
echo ""

# Per-evaluation logs and summary fragments. Concurrent runs must not append to
# one file, and interleaved stdout from several simulators is unreadable.
RUN_DIR="$SCRIPT_DIR/.eval_logs"
rm -rf "$RUN_DIR"
mkdir -p "$RUN_DIR"

# Runs one evaluation and writes its own log and summary fragment. Exported so
# the worker shells started by xargs can call it.
run_one_eval() {
    IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$1"
    : "${eval_results_dir:=$eval_dir}"
    slug=$(printf '%s' "$eval_name" | tr ' /' '__')

    # Workload directory, environment file and results directory are independent parameters, so
    # one workload set can be evaluated under several clock patterns writing to separate folders.
    eval_args=("$eval_dir" --results-dir "$eval_results_dir")
    # An `if` rather than `[ ... ] && ...`: the latter returns non-zero when the row carries no
    # extra args, which under `set -e` would abort the whole suite.
    if [ -n "$eval_extra_args" ]; then
        # Deliberately unquoted: ExtraArgs is a flag list, and each flag must reach the binary
        # as its own argument.
        # shellcheck disable=SC2206
        eval_args+=($eval_extra_args)
    fi
    if [ -n "$eval_env" ]; then
        if [ ! -f "$eval_env" ]; then
            echo "  FAILED: $eval_name; environment file not found: $eval_env"
            return 1
        fi
        eval_args+=(--environment "$eval_env")
    fi

    # `set -e` does not reach the worker shells xargs starts, so the simulator's
    # exit status is checked explicitly. Otherwise a crashed run would be
    # reported as a completed one.
    rc=0
    if [ "$PARALLEL_MODE" -eq 1 ]; then
        echo "  started: $eval_name"
        "$eval_bin" "${eval_args[@]}" > "$RUN_DIR/$slug.log" 2>&1 || rc=$?
    else
        echo "============================================================"
        echo "Running: $eval_name"
        echo "Workload directory: $eval_dir"
        echo "Results directory: $eval_results_dir"
        echo "============================================================"
        set +e
        set -o pipefail
        "$eval_bin" "${eval_args[@]}" 2>&1 | tee "$RUN_DIR/$slug.log"
        rc=$?
        set +o pipefail
        set -e
    fi

    if [ "$rc" -ne 0 ]; then
        echo "  FAILED: $eval_name (exit $rc); see $RUN_DIR/$slug.log"
        return "$rc"
    fi

    status_file="$eval_results_dir/status_results.csv"
    not_converged_count=0
    if [ -f "$status_file" ]; then
        not_converged_count=$(awk -F',' '$2 ~ /NOT_CONVERGED/ {count++} END {print count+0}' "$status_file")
    else
        echo "Warning: status_results.csv not found in $eval_results_dir"
    fi

    {
        echo "Completed: $eval_name"
        echo "Workload Directory: $eval_dir"
        echo "Results Directory: $eval_results_dir"
        echo "NOT_CONVERGED workloads count: $not_converged_count"
        echo "------------------------------------------------------------"
    } > "$RUN_DIR/$slug.summary"

    echo "  finished: $eval_name (NOT_CONVERGED count: $not_converged_count)"
}
export -f run_one_eval
export RUN_DIR

if [ "$JOBS" -gt 1 ]; then
    PARALLEL_MODE=1; export PARALLEL_MODE
    # A failing evaluation must fail the script, so check xargs' exit status.
    if ! printf '%s\n' "${SELECTED[@]}" \
        | xargs -P "$JOBS" -I{} bash -c 'run_one_eval "$@"' _ {}; then
        echo ""
        echo "Error: at least one evaluation failed. Logs are in $RUN_DIR/"
        exit 1
    fi
else
    PARALLEL_MODE=0; export PARALLEL_MODE
    for eval_entry in "${SELECTED[@]}"; do
        run_one_eval "$eval_entry"
    done
fi

# Stitch the fragments together in the declared order, so the summary reads the
# same whether the run was parallel or sequential.
for eval_entry in "${SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
    : "${eval_results_dir:=$eval_dir}"
    slug=$(printf '%s' "$eval_name" | tr ' /' '__')
    [ -f "$RUN_DIR/$slug.summary" ] && cat "$RUN_DIR/$slug.summary" >> "$EVALS_OUTPUT"
done
echo ""

echo "============================================================"
echo "All evaluations completed successfully!"
echo "Summary written to $EVALS_OUTPUT:"
echo "============================================================"
cat "$EVALS_OUTPUT"

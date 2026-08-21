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
  -h, --help        Show this message.

Examples:
  ./simulation_evals.sh --clean-only --only ssi        # clean just the two SSI evals
  ./simulation_evals.sh --clean --only "Spanner MRR"   # clean + re-run one eval
  ./simulation_evals.sh --only ssi,dsql                # run two, clean nothing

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
        -h|--help)     usage; exit 0 ;;
        *)             echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
    esac
    shift
done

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

# Define evaluations to run sequentially: (Name, Binary, WorkloadDir)
EVALUATIONS=(
    "Spanner SRR|$SPANNER_BIN|$SCRIPT_DIR/2pl_simulator/HOT_COLD_Simple_Workload_SRR"
    "Spanner MRR|$SPANNER_BIN|$SCRIPT_DIR/2pl_simulator/HOT_COLD_Simple_Workload_MRR"
    "Cockroach SRR|$COCKROACH_BIN|$SCRIPT_DIR/cockroach_simulation/HOT_COLD_SIMPLE_WORKLOAD_SRR/no_clock_error"
    "Cockroach MRR|$COCKROACH_BIN|$SCRIPT_DIR/cockroach_simulation/HOT_COLD_SIMPLE_WORKLOAD_MRR/no_clock_error"
    "DSQL MRR|$DSQL_BIN|$SCRIPT_DIR/dsql_simulator/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "Sunstorm SRR|$SUNSTORM_BIN|$SCRIPT_DIR/sunstorm_simulator/HOT_COLD_SIMPLE_WORKLOAD_SRR"
    "SingleRegion_SSI 1Attempt|$SINGLEREGION_SSI_BIN|$SCRIPT_DIR/singleregion_ssi_simulator/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt"
    "SingleRegion_SSI 3Attempts|$SINGLEREGION_SSI_BIN|$SCRIPT_DIR/singleregion_ssi_simulator/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts"
    "Spanner SingleRegion MRR|$SPANNER_BIN|$SCRIPT_DIR/2pl_simulator/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"
)

if [ "$LIST_ONLY" -eq 1 ]; then
    echo "Available evaluations:"
    for eval_entry in "${EVALUATIONS[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
        printf "  %-28s %s\n" "$eval_name" "${eval_dir#$SCRIPT_DIR/}"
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
        IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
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
            IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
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
        IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
        echo "  - $eval_name"
    done
    echo ""
fi

# Validate that every selected evaluation directory exists before doing any work,
# so a typo fails fast instead of halfway through a multi-hour run.
for eval_entry in "${SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
    if [ ! -d "$eval_dir" ]; then
        echo "Error: Workload directory for '$eval_name' does not exist: $eval_dir"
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
        IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"
        case " $CLEANED_DIRS " in
            *" $eval_dir "*) continue ;;
        esac
        CLEANED_DIRS="$CLEANED_DIRS $eval_dir"
        clean_eval_dir "$eval_dir"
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

echo "Starting sequential evaluation runs..."
echo "Results will be summarized in $EVALS_OUTPUT"
echo ""

for eval_entry in "${SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir <<< "$eval_entry"

    echo "============================================================"
    echo "Running: $eval_name"
    echo "Directory: $eval_dir"
    echo "============================================================"

    if [ ! -d "$eval_dir" ]; then
        echo "Error: Workload directory '$eval_dir' does not exist."
        exit 1
    fi

    # Execute simulation
    "$eval_bin" "$eval_dir"

    # Count NOT_CONVERGED workloads from status_results.csv
    status_file="$eval_dir/status_results.csv"
    not_converged_count=0
    if [ -f "$status_file" ]; then
        not_converged_count=$(awk -F',' '$2 ~ /NOT_CONVERGED/ {count++} END {print count+0}' "$status_file")
    else
        echo "Warning: status_results.csv not found in $eval_dir"
    fi

    # Append to evals.txt
    echo "Completed: $eval_name" >> "$EVALS_OUTPUT"
    echo "Workload Directory: $eval_dir" >> "$EVALS_OUTPUT"
    echo "NOT_CONVERGED workloads count: $not_converged_count" >> "$EVALS_OUTPUT"
    echo "------------------------------------------------------------" >> "$EVALS_OUTPUT"

    echo ""
    echo "Finished $eval_name (NOT_CONVERGED count: $not_converged_count)"
    echo ""
done

echo "============================================================"
echo "All evaluations completed successfully!"
echo "Summary written to $EVALS_OUTPUT:"
echo "============================================================"
cat "$EVALS_OUTPUT"

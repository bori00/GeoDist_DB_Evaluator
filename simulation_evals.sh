#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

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
EXCLUDE_FILTERS=()
# Evaluations to run at once. 1 = sequential, the historical behaviour.
JOBS=1
# 1 = pass --export-waiting-queue-stats to every Spanner and Cockroach row.
WAITING_QUEUE_STATS=0
# 1 = drop --lower-difficulty-status from every row, so none waits for another.
NO_PRUNING=0
# 1 = pass --no-plot to every row: no per-workload plot data CSVs and no PNGs.
NO_PLOT=0
# 1 = drop every SIMULATION_KILLED workload from the selected rows' result CSVs before running,
# so the batch runners simulate them again instead of skipping them as already evaluated.
RETRY_KILLED=0
# Empty = the default log and summary paths; otherwise both carry _<label>, so two invocations
# can run at once without one wiping the other's logs and exit-code files.
LABEL=""
# Empty = the simulators' default seed; otherwise every row runs with --seed and writes into the
# seed_<N> subdirectory of its usual results directory.
SEED=""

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
  -x, --exclude PAT Drop evaluations whose name matches PAT (case-insensitive
                    substring) from cleaning and running. Repeatable, and accepts
                    a comma-separated list. Applied after --only, so the two
                    combine: --only wrtt --exclude sunstorm runs the sweep
                    without its Sunstorm rows.
  -l, --list        List the evaluation names and exit.
  -j, --jobs N      Run N evaluations concurrently (default 1 = sequential).
                    Scheduling is dependency-driven: a WRTT sweep row prunes
                    from the WRTT below it, so it starts as soon as that one
                    run finishes -- not when its whole WRTT does. Every slot a
                    finishing job frees is refilled at once. Workloads *inside*
                    one evaluation stay sequential, because pruning depends on
                    the order they are evaluated in.
                    "-j 0" uses one job per CPU core.
  -w, --waiting-queue-stats
                    Also write the lock waiting-queue depth over time for every
                    Spanner and Cockroach row:
                    <results dir>/plots/<workload>_waiting_queue.{csv,png}.
                    Off by default: the series are large and slow to plot.
      --no-plot     Pass --no-plot to every simulator: neither the per-workload
                    plot data CSVs nor the PNGs are written.
      --no-pruning  Do not prune from lower-difficulty runs: every workload is
                    simulated, and no row waits for another, so with --jobs all
                    rows start at once. Slower per row for the hard workloads.
  -s, --seed N      Pass --seed N to every simulator and write each row's results
                    to <its results dir>/seed_N instead, so a seed sweep keeps
                    the default-seed results. Rows that prune from a lower-
                    difficulty run prune from that run's seed_N results.
                    --clean and --list follow the seed subdirectories too.
      --retry-killed
                    Re-run the workloads recorded as SIMULATION_KILLED (e.g. by
                    the OOM killer) in the selected rows: their rows are removed
                    from every result CSV in the row's results directory, and
                    the batch runner then simulates them like any unevaluated
                    workload. Everything else is left alone, so no --clean.
      --label NAME  Write the summary to simulation_evals_NAME.txt and the logs
                    to .eval_logs_NAME/ instead of the default paths. Required
                    when two invocations run at the same time: each one wipes
                    its log directory on start and polls it for finished jobs.
                    Start the second only after the first has finished building,
                    since both build into build/.
  -h, --help        Show this message.

Examples:
  ./simulation_evals.sh --clean-only --only ssi        # clean just the two SSI evals
  ./simulation_evals.sh --clean --only "Spanner MRR"   # clean + re-run one eval
  ./simulation_evals.sh --only ssi,dsql                # run two, clean nothing
  ./simulation_evals.sh --exclude sunstorm             # run everything but Sunstorm
  ./simulation_evals.sh --clean --jobs 0               # full re-run, all cores
  ./simulation_evals.sh --only wrtt --seed 7           # same sweep, into */seed_7/

Reproducibility note: all simulators are seeded with kDefaultWorkloadSeed = 42
(--seed overrides it), so two clean runs must produce byte-identical CSVs. To verify:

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
        -x|--exclude)
            if [ -z "$2" ]; then echo "Error: --exclude needs a pattern"; exit 1; fi
            IFS=',' read -r -a _pats <<< "$2"
            for _p in "${_pats[@]}"; do
                [ -n "$_p" ] && EXCLUDE_FILTERS+=("$_p")
            done
            shift ;;
        --exclude=*)
            IFS=',' read -r -a _pats <<< "${1#--exclude=}"
            for _p in "${_pats[@]}"; do
                [ -n "$_p" ] && EXCLUDE_FILTERS+=("$_p")
            done ;;
        -j|--jobs)
            if [ -z "$2" ]; then echo "Error: --jobs needs a number"; exit 1; fi
            JOBS="$2"; shift ;;
        --jobs=*)      JOBS="${1#--jobs=}" ;;
        -w|--waiting-queue-stats) WAITING_QUEUE_STATS=1 ;;
        --no-pruning)  NO_PRUNING=1 ;;
        --no-plot)     NO_PLOT=1 ;;
        --retry-killed) RETRY_KILLED=1 ;;
        -s|--seed)
            if [ -z "$2" ]; then echo "Error: --seed needs a number"; exit 1; fi
            SEED="$2"; shift ;;
        --seed=*)      SEED="${1#--seed=}" ;;
        --label)
            if [ -z "$2" ]; then echo "Error: --label needs a name"; exit 1; fi
            LABEL="$2"; shift ;;
        --label=*)     LABEL="${1#--label=}" ;;
        -h|--help)     usage; exit 0 ;;
        *)             echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
    esac
    shift
done

case "$JOBS" in
    ''|*[!0-9]*) echo "Error: --jobs needs a non-negative integer, got '$JOBS'"; exit 1 ;;
esac
[ "$JOBS" -eq 0 ] && JOBS="$(nproc)"

case "$SEED" in
    *[!0-9]*) echo "Error: --seed needs a non-negative integer, got '$SEED'"; exit 1 ;;
esac
case "$LABEL" in
    *[!A-Za-z0-9_.-]*) echo "Error: --label may only contain letters, digits, '_', '.' and '-', got '$LABEL'"; exit 1 ;;
esac
EVALS_OUTPUT="$SCRIPT_DIR/simulation_evals${LABEL:+_$LABEL}.txt"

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

# Evaluation row format:
#   Name | Binary | WorkloadDir | EnvironmentFile | ResultsDir | ExtraArgs
#
# ExtraArgs is optional and word-split, so it carries plain flags only -- no paths with spaces.
# It exists for diagnostics a normal run should not pay for, such as --plot-clock-samples.
#
# Spanner, Cockroach and DSQL keep their workloads in the set's root folder and put one subfolder
# per clock pattern beneath it. That subfolder holds the environment file and receives the results,
# so the same workloads can be evaluated under several clock settings side by side. The other
# simulators are not clock-sensitive: they take no environment file and write into their workload
# directory.
#
# Nothing is declared here any more. The nine rows that used to be -- Spanner and Cockroach
# SRR+MRR, Spanner SingleRegion MRR, DSQL MRR, Sunstorm SRR, and the two SSI sets -- named the
# unsuffixed workload directories, and every one of those is now a symlink to its _WRTT100ms
# counterpart. They were therefore the WRTT100ms runs under a second name, writing the very same
# status_results.csv as the sweep's own WRTT100ms rows. eval_sets/wrtt_sweep.sh covers the same
# ground and, unlike these did, waits for WRTT50ms so it can prune from it. Declare new
# evaluations as a file in eval_sets/ rather than here.
EVALUATIONS=()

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

# With --seed, every row is rewritten once here, so the rest of the script -- filtering, cleaning,
# listing, dependency gating, running -- sees seeded rows and needs no further seed handling. The
# results directory (defaulting to the workload directory, as it does everywhere below) gets a
# seed_<N> subdirectory, the --lower-difficulty-status path is moved to the producer's seed
# subdirectory so the dependency graph still matches it to a selected row, and --seed is appended.
if [ -n "$SEED" ]; then
    _seeded=()
    for eval_entry in "${EVALUATIONS[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        eval_results_dir="${eval_results_dir%/}/seed_$SEED"
        # shellcheck disable=SC2086
        set -- $eval_extra_args
        _seeded_args=()
        while [ "$#" -gt 0 ]; do
            case "$1" in
                --lower-difficulty-status|--lower_difficulty_status)
                    _dep_dir="$(dirname "$2")"
                    _seeded_args+=("$1" "${_dep_dir%/}/seed_$SEED/$(basename "$2")")
                    shift ;;
                *) _seeded_args+=("$1") ;;
            esac
            shift
        done
        _seeded_args+=(--seed "$SEED")
        _seeded+=("$eval_name|$eval_bin|$eval_dir|$eval_env|$eval_results_dir|${_seeded_args[*]}")
    done
    EVALUATIONS=("${_seeded[@]}")
    set --
    unset _seeded _seeded_args _dep_dir
fi

# Apply --only, then --exclude. Matching is case-insensitive substring against the
# eval name, so "ssi" selects both SSI entries and "Spanner MRR" selects exactly one.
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
fi

# Apply --exclude on top of whatever --only left, with the same case-insensitive
# substring matching. A pattern that matches nothing is a typo here too.
if [ "${#EXCLUDE_FILTERS[@]}" -gt 0 ]; then
    _kept=()
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        lname=$(printf '%s' "$eval_name" | tr '[:upper:]' '[:lower:]')
        _drop=0
        for pat in "${EXCLUDE_FILTERS[@]}"; do
            lpat=$(printf '%s' "$pat" | tr '[:upper:]' '[:lower:]')
            case "$lname" in *"$lpat"*) _drop=1; break ;; esac
        done
        [ "$_drop" -eq 0 ] && _kept+=("$eval_entry")
    done

    for pat in "${EXCLUDE_FILTERS[@]}"; do
        lpat=$(printf '%s' "$pat" | tr '[:upper:]' '[:lower:]')
        matched=0
        for eval_entry in "${EVALUATIONS[@]}"; do
            IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
            lname=$(printf '%s' "$eval_name" | tr '[:upper:]' '[:lower:]')
            case "$lname" in *"$lpat"*) matched=1; break ;; esac
        done
        if [ "$matched" -eq 0 ]; then
            echo "Error: --exclude '$pat' matched no evaluation. Use --list to see the names."
            exit 1
        fi
    done

    SELECTED=("${_kept[@]}")
    unset _kept _drop
fi

if [ "${#ONLY_FILTERS[@]}" -gt 0 ] || [ "${#EXCLUDE_FILTERS[@]}" -gt 0 ]; then
    if [ "${#SELECTED[@]}" -eq 0 ]; then
        echo "Error: the given --only/--exclude filters leave no evaluation to run."
        exit 1
    fi
    echo "Selected ${#SELECTED[@]} of ${#EVALUATIONS[@]} evaluation(s):"
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        echo "  - $eval_name"
    done
    echo ""
fi

if [ "$NO_PRUNING" -eq 1 ]; then
    _unpruned=()
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        # shellcheck disable=SC2086
        set -- $eval_extra_args
        _kept_args=()
        while [ "$#" -gt 0 ]; do
            case "$1" in
                --lower-difficulty-status|--lower_difficulty_status) shift ;;
                *) _kept_args+=("$1") ;;
            esac
            shift
        done
        _unpruned+=("$eval_name|$eval_bin|$eval_dir|$eval_env|$eval_results_dir|${_kept_args[*]}")
    done
    SELECTED=("${_unpruned[@]}")
    set --
    unset _unpruned _kept_args
fi

# Listing happens after filtering, so --list doubles as a dry run for
# --only/--exclude: it shows exactly the rows a real run would execute.
if [ "$LIST_ONLY" -eq 1 ]; then
    echo "Available evaluations:"
    for eval_entry in "${SELECTED[@]}"; do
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

# A WRTT sweep row passes --lower-difficulty-status pointing at the next WRTT
# down, and the batch runners treat a missing file as a hard error. So a row
# must not start before the run that writes that file has finished.
#
# The dependency is the flag itself, never the name: a row without it -- every
# non-sweep evaluation, and the bottom of the sweep, whose rows set no flag --
# has nothing to wait for and can start at once.

# The status CSV a row prunes from, empty when it prunes from nothing.
# ExtraArgs is a flag list, so word splitting is the whole parse.
dep_status_of() {
    local extra="$1"
    # shellcheck disable=SC2086
    set -- $extra
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --lower-difficulty-status|--lower_difficulty_status)
                printf '%s' "$2"; return 0 ;;
        esac
        shift
    done
}

# The directory of that status CSV, empty when the row prunes from nothing.
dep_dir_of() {
    local path
    path="$(dep_status_of "$1")"
    [ -n "$path" ] || return 0
    path="$(dirname "$path")"
    printf '%s' "${path%/}"
}

# Whether a row whose producer failed can still run. Pruning reads only the
# ABORT_SATURATED rows on disk, so a partial status CSV just prunes less; only a
# missing one is a hard error in the runner.
can_prune_from_partial() {
    local status
    status="$(dep_status_of "$1")"
    [ -z "$status" ] || [ -f "$status" ]
}

# The WRTT a row's name carries, or 0. Only an ordering hint: it puts producers
# before the rows that prune from them, so a front-to-back scan of SELECTED is a
# valid order to run in and a sensible order to dispatch in. The gating is done
# by the dependency graph below, not by this number.
wrtt_of() {
    local wrtt
    wrtt=$(printf '%s' "$1" | sed -n 's/.*WRTT\([0-9][0-9]*\)ms.*/\1/p')
    printf '%s' "${wrtt:-0}"
}

# Sort, keeping declaration order inside a group: the index is the tie-breaker,
# so a stable sort is not required of the platform's sort(1). Rows that prune
# from nothing sort first, the rest by their WRTT.
_ordered=()
while IFS=$'\t' read -r _ _ _row; do
    _ordered+=("$_row")
done < <(
    _idx=0
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        _key=0
        [ -n "$(dep_dir_of "$eval_extra_args")" ] && _key=$(wrtt_of "$eval_name")
        printf '%012d\t%06d\t%s\n' "$_key" "$_idx" "$eval_entry"
        _idx=$((_idx + 1))
    done | sort -k1,1n -k2,2n
)
SELECTED=("${_ordered[@]}")
unset _ordered _idx _key _row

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

# Every aggregate CSV a results directory may hold, all keyed by the workload in column 1.
RESULT_CSVS=("${GENERATED_FILES[@]}" clock_stall_results.csv ro_read_paths_results.csv)

# Removes the rows of the given workloads (exact column-1 matches) from every result CSV in a
# results directory, so the batch runner no longer sees them as evaluated.
remove_workload_rows() {
    local dir="$1"; shift
    local keys_file csv tmp
    keys_file="$(mktemp)"
    printf '%s\n' "$@" > "$keys_file"
    for csv in "${RESULT_CSVS[@]}"; do
        [ -f "$dir/$csv" ] || continue
        tmp="$(mktemp)"
        awk -F',' 'NR == FNR { keys[$1] = 1; next } FNR == 1 || !($1 in keys)' "$keys_file" "$dir/$csv" > "$tmp"
        mv "$tmp" "$dir/$csv"
    done
    rm -f "$keys_file"
}

# --retry-killed: forget the SIMULATION_KILLED workloads of every selected row. Done before the
# run, directory by directory, so the runner picks them up as unevaluated. A killed workload
# pruned nothing, so nothing else needs re-running.
if [ "$RETRY_KILLED" -eq 1 ]; then
    echo "============================================================"
    echo "Dropping SIMULATION_KILLED workloads so they run again..."
    echo "============================================================"
    RETRIED_DIRS=""
    for eval_entry in "${SELECTED[@]}"; do
        IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
        : "${eval_results_dir:=$eval_dir}"
        case " $RETRIED_DIRS " in
            *" $eval_results_dir "*) continue ;;
        esac
        RETRIED_DIRS="$RETRIED_DIRS $eval_results_dir"
        status_file="$eval_results_dir/status_results.csv"
        if [ "$eval_bin" = "$SUNSTORM_BIN" ]; then
            status_file="$eval_results_dir/sunstorm_simulation_status.csv"
        fi
        [ -f "$status_file" ] || continue
        mapfile -t _killed < <(awk -F',' 'NR > 1 && $2 == "SIMULATION_KILLED" { print $1 }' "$status_file" | sort -u)
        [ "${#_killed[@]}" -gt 0 ] || continue
        remove_workload_rows "$eval_results_dir" "${_killed[@]}"
        echo "  $eval_name: ${#_killed[@]} workload(s) will run again"
        printf '    %s\n' "${_killed[@]}"
    done
    unset RETRIED_DIRS _killed status_file
    echo ""
fi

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
RUN_DIR="$SCRIPT_DIR/.eval_logs${LABEL:+_$LABEL}"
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
    if [ "$NO_PLOT" -eq 1 ]; then
        eval_args+=(--no-plot)
    fi
    if [ "$WAITING_QUEUE_STATS" -eq 1 ] &&
       { [ "$eval_bin" = "$SPANNER_BIN" ] || [ "$eval_bin" = "$COCKROACH_BIN" ]; }; then
        case " $eval_extra_args " in
            *" --export-waiting-queue-stats "*) ;;
            *) eval_args+=(--export-waiting-queue-stats) ;;
        esac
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
    #
    # A simulator killed mid-workload (the OOM killer's SIGKILL cannot be caught) leaves that
    # workload's name in .running_workload. Relaunching records it as SIMULATION_KILLED and resumes
    # the rest of the set; each relaunch retires one workload, so this ends. A stale marker, e.g.
    # from a run stopped with Ctrl-C, is dropped first, so only kills seen here are recorded.
    running_marker="$eval_results_dir/.running_workload"
    rm -f "$running_marker"
    : > "$RUN_DIR/$slug.log"
    if [ "$PARALLEL_MODE" -eq 1 ]; then
        echo "  started: $eval_name"
    else
        echo "============================================================"
        echo "Running: $eval_name"
        echo "Workload directory: $eval_dir"
        echo "Environment file: ${eval_env:-none}"
        echo "Results directory: $eval_results_dir"
        echo "============================================================"
    fi
    while :; do
        rc=0
        if [ "$PARALLEL_MODE" -eq 1 ]; then
            "$eval_bin" "${eval_args[@]}" >> "$RUN_DIR/$slug.log" 2>&1 || rc=$?
        else
            set +e
            set -o pipefail
            "$eval_bin" "${eval_args[@]}" 2>&1 | tee -a "$RUN_DIR/$slug.log"
            rc=$?
            set +o pipefail
            set -e
        fi
        if [ "$rc" -ne 137 ] || [ ! -f "$running_marker" ]; then break; fi
        echo "  relaunching: $eval_name (exit $rc while simulating $(cat "$running_marker"))"
    done

    if [ "$rc" -ne 0 ]; then
        echo "  FAILED: $eval_name (exit $rc); see $RUN_DIR/$slug.log"
        return "$rc"
    fi

    # Sunstorm names its status file differently from every other simulator.
    status_file="$eval_results_dir/status_results.csv"
    if [ "$eval_bin" = "$SUNSTORM_BIN" ]; then
        status_file="$eval_results_dir/sunstorm_simulation_status.csv"
    fi
    if [ ! -f "$status_file" ]; then
        echo "  FAILED: $eval_name; status file not found: $status_file"
        return 1
    fi
    not_converged_count=$(awk -F',' '$2 ~ /NOT_CONVERGED/ {count++} END {print count+0}' "$status_file")
    stopped_count=$(awk -F',' '$2 ~ /SIMULATION_STOPPED/ {count++} END {print count+0}' "$status_file")
    killed_count=$(awk -F',' '$2 ~ /SIMULATION_KILLED/ {count++} END {print count+0}' "$status_file")

    # A workload that threw (e.g. std::bad_alloc) is logged and skipped by the batch runner, which
    # still exits 0, so it shows up only as a workload without a status row. Workload files are
    # picked as the runners pick them (BatchCommon.h IsWorkloadFile); names are compared without
    # ".json", which some runners keep.
    missing_workloads=$(comm -23 \
        <(find "$eval_dir" -maxdepth 1 -type f -name '*.json' ! -name 'config*' ! -name 'environment.json' \
              ${eval_env:+! -samefile "$eval_env"} -printf '%f\n' | sed 's/\.json$//' | sort -u) \
        <(awk -F',' 'NR > 1 {sub(/\.json$/, "", $1); print $1}' "$status_file" | sort -u))
    missing_count=$(printf '%s' "$missing_workloads" | grep -c . || true)

    {
        echo "Completed: $eval_name"
        echo "Workload Directory: $eval_dir"
        echo "Environment File: ${eval_env:-none}"
        echo "Results Directory: $eval_results_dir"
        echo "NOT_CONVERGED workloads count: $not_converged_count"
        echo "SIMULATION_STOPPED workloads count: $stopped_count"
        echo "SIMULATION_KILLED workloads count: $killed_count"
        if [ "$missing_count" -gt 0 ]; then
            echo "Missing results: $missing_count (see $RUN_DIR/$slug.log)"
            printf '  %s\n' $missing_workloads
        fi
        echo "------------------------------------------------------------"
    } > "$RUN_DIR/$slug.summary"

    if [ "$missing_count" -gt 0 ]; then
        echo "  finished: $eval_name (NOT_CONVERGED count: $not_converged_count, SIMULATION_STOPPED count: $stopped_count, SIMULATION_KILLED count: $killed_count, missing results: $missing_count, see $RUN_DIR/$slug.log)"
    else
        echo "  finished: $eval_name (NOT_CONVERGED count: $not_converged_count, SIMULATION_STOPPED count: $stopped_count, SIMULATION_KILLED count: $killed_count)"
    fi
}

# Build the dependency graph, used by both modes: a row's producer is the selected
# row whose results directory holds the status CSV that row prunes from. -1 means no
# producer -- either the row prunes from nothing, or from a run outside this
# selection, whose file has to be on disk already (the runner errors if not).
_results_dirs=()
for eval_entry in "${SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "$eval_entry"
    : "${eval_results_dir:=$eval_dir}"
    _results_dirs+=("${eval_results_dir%/}")
done

ROW_PRODUCER=(); ROW_STATE=(); _dep_count=0
for _i in "${!SELECTED[@]}"; do
    IFS="|" read -r eval_name eval_bin eval_dir eval_env eval_results_dir eval_extra_args <<< "${SELECTED[$_i]}"
    ROW_STATE+=(pending)
    _dep="$(dep_dir_of "$eval_extra_args")"
    _producer=-1
    if [ -n "$_dep" ]; then
        _dep_count=$((_dep_count + 1))
        for _j in "${!_results_dirs[@]}"; do
            if [ "${_results_dirs[$_j]}" = "$_dep" ]; then _producer=$_j; break; fi
        done
    fi
    ROW_PRODUCER+=("$_producer")
done
echo "$_dep_count of ${#SELECTED[@]} evaluation(s) prune from a lower-difficulty run."
echo ""

if [ "$JOBS" -gt 1 ]; then
    PARALLEL_MODE=1

    # Dispatch loop. A row goes the moment its producer is done, so the slot a
    # finishing job frees is refilled immediately -- there is no barrier between
    # WRTTs, only the individual edges. SELECTED is ordered producers-first, so
    # scanning it front to back prefers the rows that unblock the most work.
    mkdir -p "$RUN_DIR/rc"
    declare -A _pid_row=()
    _failed=0

    while :; do
        # Reap: a job writes its exit code as its last act, so the file appearing
        # is what marks it finished. Counting the map, rather than decrementing a
        # counter, keeps the slot count right even when two land at once.
        for _pid in "${!_pid_row[@]}"; do
            _i="${_pid_row[$_pid]}"
            [ -f "$RUN_DIR/rc/$_i" ] || continue
            unset "_pid_row[$_pid]"
            if [ "$(cat "$RUN_DIR/rc/$_i")" -eq 0 ]; then
                ROW_STATE[$_i]=done
            else
                ROW_STATE[$_i]=failed
                _failed=$((_failed + 1))
            fi
        done

        # Start everything that is ready and fits.
        for _i in "${!SELECTED[@]}"; do
            [ "${#_pid_row[@]}" -ge "$JOBS" ] && break
            [ "${ROW_STATE[$_i]}" = pending ] || continue

            _producer="${ROW_PRODUCER[$_i]}"
            if [ "$_producer" -ge 0 ]; then
                case "${ROW_STATE[$_producer]}" in
                    done) ;;
                    failed|skipped)
                        IFS="|" read -r eval_name _ _ _ _ eval_extra_args <<< "${SELECTED[$_i]}"
                        if ! can_prune_from_partial "$eval_extra_args"; then
                            echo "  skipped: $eval_name (the run it prunes from wrote no status file)"
                            ROW_STATE[$_i]=skipped
                            continue
                        fi
                        echo "  warning: $eval_name prunes from a run that did not finish; pruning less" ;;
                    *) continue ;;
                esac
            fi

            # `|| _rc=$?` so the caller's errexit does not kill the subshell
            # before it records the status.
            { _rc=0; run_one_eval "${SELECTED[$_i]}" || _rc=$?; echo "$_rc" > "$RUN_DIR/rc/$_i"; } &
            _pid_row[$!]=$_i
            ROW_STATE[$_i]=running
        done

        _left=0
        for _state in "${ROW_STATE[@]}"; do
            case "$_state" in pending|running) _left=$((_left + 1)) ;; esac
        done
        [ "$_left" -eq 0 ] && break
        # Nothing running and nothing startable: only reachable if the graph had
        # a cycle. Stop rather than spin.
        [ "${#_pid_row[@]}" -eq 0 ] && break

        # Sleep until at least one job changes state, then loop round to refill.
        wait -n >/dev/null 2>&1 || true
    done

    wait

    _skipped=0
    for _state in "${ROW_STATE[@]}"; do
        [ "$_state" = skipped ] && _skipped=$((_skipped + 1))
    done
    if [ "$_failed" -gt 0 ] || [ "$_skipped" -gt 0 ]; then
        echo ""
        echo "Error: $_failed evaluation(s) failed, $_skipped skipped. Logs are in $RUN_DIR/"
        exit 1
    fi
    unset _pid_row _results_dirs ROW_PRODUCER ROW_STATE _i _j _pid _dep _producer _state _left _rc
else
    PARALLEL_MODE=0
    # One at a time, gated by the same graph as the parallel mode: a row whose
    # producer is still pending is passed over and picked up on a later sweep, so
    # declaration order never runs a row ahead of the one it prunes from. A
    # failure does not stop the suite: later rows still run.
    _failed=0
    _skipped=0
    while :; do
        _progress=0
        for _i in "${!SELECTED[@]}"; do
            [ "${ROW_STATE[$_i]}" = pending ] || continue
            IFS="|" read -r eval_name _ _ _ _ eval_extra_args <<< "${SELECTED[$_i]}"
            _producer="${ROW_PRODUCER[$_i]}"
            if [ "$_producer" -ge 0 ] && [ "${ROW_STATE[$_producer]}" = pending ]; then
                continue
            fi
            if ! can_prune_from_partial "$eval_extra_args"; then
                echo "  skipped: $eval_name (the run it prunes from wrote no status file)"
                ROW_STATE[$_i]=skipped
                _skipped=$((_skipped + 1))
                _progress=1
                continue
            fi
            if [ "$_producer" -ge 0 ] && [ "${ROW_STATE[$_producer]}" != done ]; then
                echo "  warning: $eval_name prunes from a run that did not finish; pruning less"
            fi
            if run_one_eval "${SELECTED[$_i]}"; then
                ROW_STATE[$_i]=done
            else
                ROW_STATE[$_i]=failed
                _failed=$((_failed + 1))
            fi
            _progress=1
        done
        # No row could start on a full sweep: everything is settled, or the
        # graph had a cycle. Stop rather than spin.
        [ "$_progress" -eq 1 ] || break
    done
    for _i in "${!SELECTED[@]}"; do
        if [ "${ROW_STATE[$_i]}" = pending ]; then
            IFS="|" read -r eval_name _ _ _ _ _ <<< "${SELECTED[$_i]}"
            echo "  skipped: $eval_name (its producer never ran)"
            _skipped=$((_skipped + 1))
        fi
    done
    if [ "$_failed" -gt 0 ] || [ "$_skipped" -gt 0 ]; then
        echo ""
        echo "Error: $_failed evaluation(s) failed, $_skipped skipped. Logs are in $RUN_DIR/"
        exit 1
    fi
    unset _results_dirs ROW_PRODUCER ROW_STATE _i _dep _producer _progress
fi
echo ""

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

#!/usr/bin/env bash
#
# Copies the existing simulation results into their _WRTT100ms counterparts.
#
# The unsuffixed workload sets were all evaluated at WRTT 100 ms, and the translators now name
# their output <set>_WRTT<value>ms. This moves the results across so the WRTT100 sets are complete
# and the sweep has a baseline to compare against.
#
# The 175 workload JSONs are deliberately not copied: they are already in the target and byte-
# identical to the source (verified per set), so copying them would be pure churn. Everything else
# comes over -- the clock_pattern_*/max_offset_*/no_clock_error result subdirectories with their
# environment.json, aggregate CSVs and plots, and the flat per-workload stats of the Family B sets.
#
# Nothing is deleted: there is no --delete, so this only adds and is safe to re-run.
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Sets that have a _WRTT100ms counterpart. Deliberately absent:
#   dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR_NO_RETRY  -- no generator, so no WRTT variant exists
#   */CLOCK_SAMPLE_PLOTS                        -- their own sets, not WRTT variants
SETS=(
    "simulations/2pl/HOT_COLD_Simple_Workload_MRR"
    "simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"
    "simulations/2pl/HOT_COLD_Simple_Workload_SRR"
    "simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"
    "simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt"
    "simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts"
    "simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR"
)

DRY_RUN=0

usage() {
    cat <<'USAGE'
Usage: WRTT100ms_copy.sh [-n|--dry-run] [-h|--help]

Copies results from each unsuffixed workload set into its _WRTT100ms counterpart.
Workload JSONs are skipped; they are already present and identical.

  -n, --dry-run   Show what rsync would transfer, without writing anything.
  -h, --help      Show this message.
USAGE
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -n|--dry-run) DRY_RUN=1 ;;
        -h|--help)    usage; exit 0 ;;
        *)            echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
    esac
    shift
done

if ! command -v rsync >/dev/null 2>&1; then
    echo "Error: rsync not found."; exit 1
fi

# Check every source and target before copying anything, so a missing target set fails up front
# rather than after some of the results have already been written.
for set_dir in "${SETS[@]}"; do
    if [ ! -d "$SCRIPT_DIR/$set_dir" ]; then
        echo "Error: source set not found: $set_dir"; exit 1
    fi
    if [ ! -d "${SCRIPT_DIR}/${set_dir}_WRTT100ms" ]; then
        echo "Error: target set not found: ${set_dir}_WRTT100ms"
        echo "       Generate it first:"
        echo "         workloads/generate_simulator_workloads.sh 100"
        exit 1
    fi
done

RSYNC_FLAGS=(-a --exclude='/simple_workload_*.json')
if [ "$DRY_RUN" -eq 1 ]; then
    RSYNC_FLAGS+=(--dry-run --stats)
    echo "Dry run -- nothing will be written."
fi

for set_dir in "${SETS[@]}"; do
    echo "============================================================"
    echo "$set_dir -> ${set_dir}_WRTT100ms"
    # Trailing slash on the source copies its contents rather than nesting the directory itself
    # inside the target.
    rsync "${RSYNC_FLAGS[@]}" "$SCRIPT_DIR/$set_dir/" "${SCRIPT_DIR}/${set_dir}_WRTT100ms/"
done

echo "============================================================"
if [ "$DRY_RUN" -eq 1 ]; then
    echo "Dry run complete; nothing was written."
else
    echo "Copied ${#SETS[@]} set(s) into their _WRTT100ms counterparts."
fi

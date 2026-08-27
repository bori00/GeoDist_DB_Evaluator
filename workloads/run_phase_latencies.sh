#!/usr/bin/env bash
#
# Runs the analytical phase-latency extraction for every config in a directory.
#
# Each config_for_phase_latencies*.json names its own model and its own output CSV, and both the
# workload paths and the output path resolve against the config's own directory -- so pointing this
# at, say, phase_latencies_WRTT50ms/ regenerates that WRTT's CSVs in place, one per model.
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
BINARY="$BUILD_DIR/latency_phases_main"

CONFIG_GLOB='config_for_phase_latencies*.json'
DRY_RUN=0
DO_BUILD=0

usage() {
    cat <<'USAGE'
Usage: run_phase_latencies.sh [OPTIONS] <directory> [directory...]

Runs latency_phases_main once per config_for_phase_latencies*.json found in each directory.
Outputs land next to the config, because that is how the config's relative paths resolve.

Options:
  -n, --dry-run   List the configs that would run, then exit.
  -b, --build     Rebuild latency_phases_main before running.
  -h, --help      Show this message.

Examples:
  ./run_phase_latencies.sh HOT_COLD_Simple_Workload_MRR/phase_latencies_WRTT50ms
  ./run_phase_latencies.sh HOT_COLD_Simple_Workload_*/phase_latencies_WRTT*ms
USAGE
}

DIRS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        -n|--dry-run) DRY_RUN=1 ;;
        -b|--build)   DO_BUILD=1 ;;
        -h|--help)    usage; exit 0 ;;
        -*)           echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
        *)            DIRS+=("$1") ;;
    esac
    shift
done

if [ "${#DIRS[@]}" -eq 0 ]; then
    echo "Error: no directory given."; echo ""; usage; exit 1
fi

# Validate every directory and collect the configs before running anything, so a typo fails
# immediately rather than after some of the CSVs have already been rewritten.
CONFIGS=()
for dir in "${DIRS[@]}"; do
    if [ ! -d "$dir" ]; then
        # An unmatched glob is passed through literally by the shell, so the argument arrives
        # here still containing its wildcards. Saying so beats "not a directory", which sends
        # people looking for a missing directory rather than at their pattern.
        case "$dir" in
            *[*?[]*)
                echo "Error: the pattern '$dir' matched nothing, so the shell passed it through"
                echo "       unchanged. Check the wildcards -- the directories are named"
                echo "       phase_latencies_WRTT<value>ms."
                ;;
            *)
                echo "Error: not a directory: $dir"
                ;;
        esac
        exit 1
    fi
    found=0
    while IFS= read -r cfg; do
        CONFIGS+=("$cfg")
        found=$((found + 1))
    done < <(find "$dir" -maxdepth 1 -type f -name "$CONFIG_GLOB" | sort)
    if [ "$found" -eq 0 ]; then
        echo "Error: no $CONFIG_GLOB in $dir"; exit 1
    fi
done

if [ "$DRY_RUN" -eq 1 ]; then
    echo "Would run ${#CONFIGS[@]} config(s):"
    printf '  %s\n' "${CONFIGS[@]}"
    exit 0
fi

if [ "$DO_BUILD" -eq 1 ]; then
    cmake -B "$BUILD_DIR" -S "$PROJECT_ROOT" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BUILD_DIR" --target latency_phases_main -j "$(nproc)"
fi

if [ ! -x "$BINARY" ]; then
    echo "Error: $BINARY not found or not executable."
    echo "Build it first, or pass --build:"
    echo "  cmake --build \"$BUILD_DIR\" --target latency_phases_main"
    exit 1
fi

echo "Running ${#CONFIGS[@]} phase-latency extraction(s)..."
FAILED=()
for cfg in "${CONFIGS[@]}"; do
    echo "============================================================"
    echo "Config: $cfg"
    # Checked explicitly rather than relying on `set -e`, so one bad config reports itself and the
    # rest still run -- these are independent extractions.
    if "$BINARY" "$cfg"; then
        :
    else
        echo "  FAILED: $cfg"
        FAILED+=("$cfg")
    fi
done

echo "============================================================"
if [ "${#FAILED[@]}" -gt 0 ]; then
    echo "${#FAILED[@]} of ${#CONFIGS[@]} config(s) failed:"
    printf '  %s\n' "${FAILED[@]}"
    exit 1
fi
echo "All ${#CONFIGS[@]} config(s) completed."

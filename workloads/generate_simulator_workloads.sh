#!/usr/bin/env bash
#
# Translates the analytical workloads into simulator workloads for one or more WRTT values.
#
# Each translator reads the phase latencies from phase_latencies_WRTT<value>ms/ and writes a
# simulator workload set named <set>_WRTT<value>ms, so a WRTT sweep produces one self-contained
# set per value without disturbing the others.
#
# The phase latencies have to exist first:
#   ./run_phase_latencies.sh HOT_COLD_Simple_Workload_*/phase_latencies_WRTT50ms
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# "<workload set directory>:<translator>:<argument>[:<extra>]", where <argument> is what the
# translator takes: "phases" for the ones that read a phase-latency CSV and therefore need the
# directory holding it, "wrtt" for SSI and Sunstorm, which build their latencies from the workload
# alone and need only the value. <extra> is appended after that -- SSI appears twice, once per
# in-database retry budget, and DSQL once more per select mode (every read FOR KEY SHARE, or
# FOR UPDATE), because each produces a genuinely different workload set.
# Every spelling produces the same <set>_WRTT<value>ms output naming.
TRANSLATORS=(
    "HOT_COLD_Simple_Workload_MRR:generate_2pl_workloads.py:phases"
    "HOT_COLD_Simple_Workload_MRR:generate_2pl_singleregion_workloads.py:phases"
    "HOT_COLD_Simple_Workload_MRR:generate_cockroach_simulator_workloads.py:phases"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_simulator_workloads.py:phases"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_simulator_workloads.py:phases:--select-for-key-share"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_simulator_workloads.py:phases:--select-for-update"
    "HOT_COLD_Simple_Workload_SRR:generate_2pl_workloads.py:phases"
    "HOT_COLD_Simple_Workload_SRR:generate_cockroach_simulator_workloads.py:phases"
    "HOT_COLD_Simple_Workload_SRR:generate_ssi_simulator_workloads.py:wrtt:1"
    "HOT_COLD_Simple_Workload_SRR:generate_ssi_simulator_workloads.py:wrtt:3"
    "HOT_COLD_Simple_Workload_SRR:generate_sunstorm_simulator_workloads.py:wrtt"
)

DRY_RUN=0

usage() {
    cat <<'USAGE'
Usage: generate_simulator_workloads.sh [OPTIONS] <wrtt_ms> [wrtt_ms...]

Runs every analytical-to-simulation translator for each given WRTT, writing
simulations/<sim>/<set>_WRTT<value>ms.

Most translators read <set>/phase_latencies_WRTT<value>ms/, so that has to exist first. SSI and
Sunstorm derive their latencies from the workload alone and only need the value.

Options:
  -n, --dry-run   List what would run, then exit.
  -h, --help      Show this message.

Examples:
  ./generate_simulator_workloads.sh 50
  ./generate_simulator_workloads.sh 10 50 100 150 200

Generate the phase latencies first if they are missing:
  ./run_phase_latencies.sh HOT_COLD_Simple_Workload_*/phase_latencies_WRTT50ms
USAGE
}

WRTTS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        -n|--dry-run) DRY_RUN=1 ;;
        -h|--help)    usage; exit 0 ;;
        -*)           echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
        *)            WRTTS+=("$1") ;;
    esac
    shift
done

if [ "${#WRTTS[@]}" -eq 0 ]; then
    echo "Error: no WRTT value given."; echo ""; usage; exit 1
fi

for wrtt in "${WRTTS[@]}"; do
    case "$wrtt" in
        ''|*[!0-9]*)
            echo "Error: WRTT must be a whole number of milliseconds, got '$wrtt'."
            echo "       Pass the value alone, not the directory: 50, not phase_latencies_WRTT50ms."
            exit 1 ;;
    esac
done

# Check every input before generating anything, so a missing extraction fails immediately rather
# than after half the sets have been written.
JOBS=()
for wrtt in "${WRTTS[@]}"; do
    for entry in "${TRANSLATORS[@]}"; do
        IFS=":" read -r set_dir translator arg_kind extra_arg <<< "$entry"
        if [ ! -f "$SCRIPT_DIR/$set_dir/$translator" ]; then
            echo "Error: translator not found: $set_dir/$translator"; exit 1
        fi
        if [ "$arg_kind" = "phases" ]; then
            translator_arg="$SCRIPT_DIR/$set_dir/phase_latencies_WRTT${wrtt}ms"
            if [ ! -d "$translator_arg" ]; then
                echo "Error: no phase latencies for WRTT ${wrtt}ms: $translator_arg"
                echo "       Generate them first:"
                echo "         ./run_phase_latencies.sh $set_dir/phase_latencies_WRTT${wrtt}ms"
                exit 1
            fi
        else
            translator_arg="$wrtt"
        fi
        JOBS+=("$wrtt|$set_dir|$translator|$translator_arg|${extra_arg:-}")
    done
done

if [ "$DRY_RUN" -eq 1 ]; then
    echo "Would run ${#JOBS[@]} translation(s):"
    for job in "${JOBS[@]}"; do
        IFS="|" read -r wrtt set_dir translator translator_arg extra_arg <<< "$job"
        printf '  WRTT %-4s %s/%s%s\n' "${wrtt}ms" "$set_dir" "$translator" "${extra_arg:+ $extra_arg}"
    done
    exit 0
fi

echo "Running ${#JOBS[@]} translation(s) for WRTT: ${WRTTS[*]}"
FAILED=()
for job in "${JOBS[@]}"; do
    IFS="|" read -r wrtt set_dir translator translator_arg extra_arg <<< "$job"
    echo "============================================================"
    echo "WRTT ${wrtt}ms: $set_dir/$translator${extra_arg:+ $extra_arg}"
    # Checked explicitly rather than via `set -e`: the translations are independent, so one bad
    # phase-latency CSV should report itself and let the rest finish.
    # ${extra_arg:+...} so an empty extra does not become an empty positional argument.
    if python3 "$SCRIPT_DIR/$set_dir/$translator" "$translator_arg" ${extra_arg:+"$extra_arg"}; then
        :
    else
        echo "  FAILED: WRTT ${wrtt}ms $set_dir/$translator${extra_arg:+ $extra_arg}"
        FAILED+=("WRTT ${wrtt}ms $set_dir/$translator${extra_arg:+ $extra_arg}")
    fi
done

echo "============================================================"
if [ "${#FAILED[@]}" -gt 0 ]; then
    echo "${#FAILED[@]} of ${#JOBS[@]} translation(s) failed:"
    printf '  %s\n' "${FAILED[@]}"
    exit 1
fi
echo "All ${#JOBS[@]} translation(s) completed."

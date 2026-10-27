#!/usr/bin/env bash
#
# Derives the read-only (RO) variants of the simulator workload sets, for every combination of the
# given WRTTs and RO percentages; see ro_workloads.py for what a variant contains.
#
# Each generator reads simulations/<sim>/<set>_WRTT<value>ms, so that set has to exist first:
#   ./generate_simulator_workloads.sh 50
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"

# "<workload set directory>:<generator>:<source set, under simulations/, without _WRTT<value>ms>[:<extra>]"
GENERATORS=(
    "HOT_COLD_Simple_Workload_MRR:generate_2pl_with_ro_workloads.py:2pl/HOT_COLD_Simple_Workload_MRR"
    "HOT_COLD_Simple_Workload_MRR:generate_cockroach_with_ro_workloads.py:cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_with_ro_workloads.py:dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_select_for_update_with_ro_workloads.py:dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR_SELECT_FOR_UPDATE"
    "HOT_COLD_Simple_Workload_MRR:generate_dsql_select_for_key_share_with_ro_workloads.py:dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR_SELECT_FOR_KEY_SHARE"
    "HOT_COLD_Simple_Workload_MRR:generate_sunstorm_with_ro_workloads.py:sunstorm/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "HOT_COLD_Simple_Workload_MRR:generate_sunstorm_with_ro_workloads.py:sunstorm/HOT_COLD_SIMPLE_WORKLOAD_MRR:--ro-replication=srr"
    "HOT_COLD_Simple_Workload_SRR:generate_2pl_with_ro_workloads.py:2pl/HOT_COLD_Simple_Workload_SRR"
    "HOT_COLD_Simple_Workload_SRR:generate_cockroach_with_ro_workloads.py:cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"
    "HOT_COLD_Simple_Workload_SRR:generate_ssi_with_ro_workloads.py:ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt:--max-attempts=1"
    "HOT_COLD_Simple_Workload_SRR:generate_ssi_with_ro_workloads.py:ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts:--max-attempts=3"
    "HOT_COLD_Simple_Workload_SRR:generate_sunstorm_with_ro_workloads.py:sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR"
)

DRY_RUN=0

usage() {
    cat <<'USAGE'
Usage: generate_ro_workloads.sh [OPTIONS] -p <ro_pct> [-p <ro_pct>...] <wrtt_ms> [wrtt_ms...]

Runs every RO workload generator for each given WRTT and RO percentage, writing
simulations/<sim>/<set>_WithRO_<ro_pct>pct_WRTT<value>ms.

Options:
  -p, --ro-pct N  RO rate per category, in % of its rate. Repeat for several values.
  -n, --dry-run   List what would run, then exit.
  -h, --help      Show this message.

Examples:
  ./generate_ro_workloads.sh -p 25 100
  ./generate_ro_workloads.sh -p 10 -p 25 -p 50 50 100 150
USAGE
}

is_whole_number() {
    case "$1" in ''|*[!0-9]*) return 1 ;; *) return 0 ;; esac
}

WRTTS=()
RO_PCTS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        -p|--ro-pct)
            if [ "$#" -lt 2 ]; then echo "Error: $1 needs a value."; echo ""; usage; exit 1; fi
            RO_PCTS+=("$2"); shift ;;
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
if [ "${#RO_PCTS[@]}" -eq 0 ]; then
    echo "Error: no RO percentage given (-p)."; echo ""; usage; exit 1
fi
for wrtt in "${WRTTS[@]}"; do
    if ! is_whole_number "$wrtt"; then
        echo "Error: WRTT must be a whole number of milliseconds, got '$wrtt'."; exit 1
    fi
done
for pct in "${RO_PCTS[@]}"; do
    if ! is_whole_number "$pct"; then
        echo "Error: RO percentage must be a whole number, got '$pct'."; exit 1
    fi
done

# Check every input before generating anything, so a missing source set fails immediately rather
# than after half the variants have been written.
JOBS=()
for wrtt in "${WRTTS[@]}"; do
    for entry in "${GENERATORS[@]}"; do
        IFS=":" read -r set_dir generator source extra_arg <<< "$entry"
        if [ ! -f "$SCRIPT_DIR/$set_dir/$generator" ]; then
            echo "Error: generator not found: $set_dir/$generator"; exit 1
        fi
        if [[ "$generator" == generate_2pl_* ]]; then
            config="$SCRIPT_DIR/$set_dir/phase_latencies_WRTT${wrtt}ms/config_for_phase_latencies_spanner.json"
            if [ ! -f "$config" ]; then
                echo "Error: Spanner's read and compute times come from $config, which is missing"; exit 1
            fi
        fi
        source_dir="$PROJECT_ROOT/simulations/${source}_WRTT${wrtt}ms"
        if [ ! -d "$source_dir" ]; then
            echo "Error: no source set for WRTT ${wrtt}ms: $source_dir"
            echo "       Generate it first: ./generate_simulator_workloads.sh $wrtt"
            exit 1
        fi
        for pct in "${RO_PCTS[@]}"; do
            JOBS+=("$wrtt|$pct|$set_dir|$generator|${extra_arg:-}")
        done
    done
done

describe() {
    printf 'WRTT %-5s RO %-4s %s/%s%s' "${1}ms" "${2}%" "$3" "$4" "${5:+ $5}"
}

if [ "$DRY_RUN" -eq 1 ]; then
    echo "Would run ${#JOBS[@]} generation(s):"
    for job in "${JOBS[@]}"; do
        IFS="|" read -r wrtt pct set_dir generator extra_arg <<< "$job"
        echo "  $(describe "$wrtt" "$pct" "$set_dir" "$generator" "$extra_arg")"
    done
    exit 0
fi

echo "Running ${#JOBS[@]} generation(s) for WRTT: ${WRTTS[*]}; RO %: ${RO_PCTS[*]}"
FAILED=()
for job in "${JOBS[@]}"; do
    IFS="|" read -r wrtt pct set_dir generator extra_arg <<< "$job"
    echo "============================================================"
    echo "$(describe "$wrtt" "$pct" "$set_dir" "$generator" "$extra_arg")"
    # The generations are independent, so one failure is reported and the rest still run.
    if ! python3 "$SCRIPT_DIR/$set_dir/$generator" --wrtt "$wrtt" --ro-pct "$pct" ${extra_arg:+"$extra_arg"}; then
        echo "  FAILED"
        FAILED+=("$(describe "$wrtt" "$pct" "$set_dir" "$generator" "$extra_arg")")
    fi
done

echo "============================================================"
if [ "${#FAILED[@]}" -gt 0 ]; then
    echo "${#FAILED[@]} of ${#JOBS[@]} generation(s) failed:"
    printf '  %s\n' "${FAILED[@]}"
    exit 1
fi
echo "All ${#JOBS[@]} generation(s) completed."

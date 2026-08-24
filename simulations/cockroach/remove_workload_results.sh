#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "Usage: $0 <results_dir> <workload_name_1|workload_list_file> [workload_name_2 ...]"
    echo ""
    echo "Examples:"
    echo "  $0 HOT_COLD_SIMPLE_WORKLOAD_MRR simple_workload_100tps_100hot_50MR"
    echo "  $0 HOT_COLD_SIMPLE_WORKLOAD_MRR simple_workload_100tps_100hot_50MR simple_workload_1000tps_100hot_50MR"
    echo "  $0 HOT_COLD_SIMPLE_WORKLOAD_MRR my_workload_list.txt"
    exit 1
fi

RESULTS_DIR="$1"
shift

if [ ! -d "$RESULTS_DIR" ]; then
    echo "Error: Directory '$RESULTS_DIR' does not exist."
    exit 1
fi

WORKLOADS=()

for arg in "$@"; do
    if [ -f "$arg" ]; then
        while IFS= read -r line || [ -n "$line" ]; do
            line="$(echo "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
            if [ -n "$line" ] && [[ ! "$line" =~ ^# ]]; then
                WORKLOADS+=("$line")
            fi
        done < "$arg"
    else
        WORKLOADS+=("$arg")
    fi
done

if [ "${#WORKLOADS[@]}" -eq 0 ]; then
    echo "Error: No valid workload names specified."
    exit 1
fi

CSV_FILES=(
    "abort_results.csv"
    "latency_results.csv"
    "stability_txns_results.csv"
    "status_results.csv"
    "throughput_results.csv"
)

echo "Target results directory: $RESULTS_DIR"
echo "Removing entries for ${#WORKLOADS[@]} workload(s):"
for wl in "${WORKLOADS[@]}"; do
    echo "  - $wl"
done
echo ""

PATTERN_FILE="$(mktemp)"
trap 'rm -f "$PATTERN_FILE"' EXIT

for wl in "${WORKLOADS[@]}"; do
    echo "$wl" >> "$PATTERN_FILE"
done

for csv in "${CSV_FILES[@]}"; do
    FILE_PATH="$RESULTS_DIR/$csv"
    if [ -f "$FILE_PATH" ]; then
        INITIAL_LINES=$(wc -l < "$FILE_PATH")
        
        HEADER=$(head -n 1 "$FILE_PATH")
        TEMP_CSV="$(mktemp)"
        echo "$HEADER" > "$TEMP_CSV"
        
        tail -n +2 "$FILE_PATH" | grep -v -F -f "$PATTERN_FILE" >> "$TEMP_CSV" || true
        
        mv "$TEMP_CSV" "$FILE_PATH"
        FINAL_LINES=$(wc -l < "$FILE_PATH")
        REMOVED=$((INITIAL_LINES - FINAL_LINES))
        echo "Updated '$csv': removed $REMOVED lines ($INITIAL_LINES -> $FINAL_LINES lines)."
    else
        echo "Notice: File '$csv' not found in '$RESULTS_DIR', skipping."
    fi
done

echo ""
echo "Successfully cleaned workload results in '$RESULTS_DIR'."

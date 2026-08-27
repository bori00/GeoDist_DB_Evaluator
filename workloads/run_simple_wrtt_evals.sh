#!/usr/bin/env bash
set -e

# Resolve paths relative to the script directory
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
LATENCY_BENCHMARK="$WORKSPACE_ROOT/build/latency_benchmark"

if [ ! -f "$LATENCY_BENCHMARK" ]; then
    echo "Error: Executable '$LATENCY_BENCHMARK' not found. Please compile the project first."
    exit 1
fi

WRTT_VALUES=(100)
WORKLOAD_DIRS=(
    "HOT_COLD_Simple_Workload_SRR"
)

for dir in "${WORKLOAD_DIRS[@]}"; do
    target_dir="$SCRIPT_DIR/$dir"
    echo "============================================================"
    echo "Running evaluations for workload: $dir"
    echo "============================================================"
    
    for wrtt in "${WRTT_VALUES[@]}"; do
        config_file="$target_dir/config_WRTT${wrtt}ms.json"
        if [ ! -f "$config_file" ]; then
            echo "Warning: Config file '$config_file' not found. Skipping."
            continue
        fi
        echo "--> Executing benchmark with WRTT = ${wrtt}ms ($config_file)..."
        "$LATENCY_BENCHMARK" "$config_file"
    done
done

echo "============================================================"
echo "All WRTT evaluations completed successfully!"
echo "============================================================"

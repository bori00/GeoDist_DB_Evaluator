#!/usr/bin/env bash

# Resolve paths relative to the script directory
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
LATENCY_BENCHMARK="$WORKSPACE_ROOT/build/latency_benchmark"

# Validate input parameter
if [ -z "$1" ]; then
    echo "Usage: $0 <target_directory_path>"
    exit 1
fi

TARGET_DIR="$1"

if [ ! -d "$TARGET_DIR" ]; then
    echo "Error: Directory '$TARGET_DIR' does not exist."
    exit 1
fi

CONFIG_FILE="$TARGET_DIR/config.json"

if [ ! -f "$CONFIG_FILE" ]; then
    echo "Error: Config file '$CONFIG_FILE' not found."
    exit 1
fi

if [ ! -f "$LATENCY_BENCHMARK" ]; then
    echo "Error: Executable '$LATENCY_BENCHMARK' not found. Please compile the project first."
    exit 1
fi

# Define output paths inside the target directory
LATENCY_OUT="$TARGET_DIR/latency_results.csv"
CONFLICT_OUT="$TARGET_DIR/conflict_results.csv"
ABORT_OUT="$TARGET_DIR/abort_probability_results.csv"

echo "Running benchmark using config: $CONFIG_FILE"
echo "Outputs will be written to: $TARGET_DIR"

"$LATENCY_BENCHMARK" "$CONFIG_FILE" "$LATENCY_OUT" "$CONFLICT_OUT" "$ABORT_OUT"

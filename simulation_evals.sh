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

# Build required simulation binaries before running
echo "============================================================"
echo "Building project binaries..."
echo "============================================================"
cmake -B "$BUILD_DIR" -S "$SCRIPT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --target 2pl_eval_batch cockroach_eval_batch -j "$(nproc)"

if [ ! -f "$SPANNER_BIN" ]; then
    echo "Error: Spanner simulator binary not found at $SPANNER_BIN"
    exit 1
fi

if [ ! -f "$COCKROACH_BIN" ]; then
    echo "Error: Cockroach simulator binary not found at $COCKROACH_BIN"
    exit 1
fi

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

# Initialize / clear evals.txt
echo "============================================================" > "$EVALS_OUTPUT"
echo "Evaluation Summary - $(date '+%Y-%m-%d %H:%M:%S')" >> "$EVALS_OUTPUT"
echo "============================================================" >> "$EVALS_OUTPUT"
echo "" >> "$EVALS_OUTPUT"

echo "Starting sequential evaluation runs..."
echo "Results will be summarized in $EVALS_OUTPUT"
echo ""

for eval_entry in "${EVALUATIONS[@]}"; do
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

#!/bin/bash
# Script to delete all generated simulation output files in HOT_COLD_Simple_Workload_MRR

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo "Removing simulation output files in $SCRIPT_DIR..."
rm -f abort_results.csv latency_results.csv throughput_results.csv status_results.csv stability_txns_results.csv
rm -f *_plot.png *_plot_data.csv *_stats.csv

echo "Cleaned all output files successfully."

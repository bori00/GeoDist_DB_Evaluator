#!/usr/bin/env python3
import sys
import os
import csv
import matplotlib.pyplot as plt
import numpy as np

def main():
    if len(sys.argv) < 2:
        print("Usage: python3 plot_simulation_results.py <csv_filepath> [output_png_filepath]")
        sys.exit(1)

    csv_filepath = sys.argv[1]
    output_png = sys.argv[2] if len(sys.argv) > 2 else "2pl_latency_plot.png"

    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)

    categories_data = {}
    with open(csv_filepath, mode='r', newline='') as f:
        reader = csv.DictReader(f)
        for row in reader:
            cat_idx = int(row['category_index'])
            start_ts = float(row['start_timestamp_ms'])
            lat = float(row['latency_ms'])

            if cat_idx not in categories_data:
                categories_data[cat_idx] = {'start_ts': [], 'latencies': []}

            categories_data[cat_idx]['start_ts'].append(start_ts)
            categories_data[cat_idx]['latencies'].append(lat)

    plt.figure(figsize=(10, 6))
    colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

    for cat_idx, data in sorted(categories_data.items()):
        color = colors[cat_idx % len(colors)]
        t = np.array(data['start_ts'])
        y = np.array(data['latencies'])

        if len(t) == 0:
            continue

        # Scatter plot of completed transaction latencies
        plt.scatter(t, y, alpha=0.4, color=color, s=15, label=f'Cat #{cat_idx} Txns')

        # Linear trendline
        if len(t) >= 2:
            slope, intercept = np.polyfit(t, y, 1)
            trendline = slope * t + intercept
            plt.plot(t, trendline, color=color, linestyle='--', linewidth=2, label=f'Cat #{cat_idx} Trend (slope={slope:.4f})')

    plt.title('2PL Simulation: Transaction Latencies & Time-Aware Trend Analysis', fontsize=14, fontweight='bold')
    plt.xlabel('Transaction Start Timestamp (ms)', fontsize=12)
    plt.ylabel('Latency (ms)', fontsize=12)
    plt.grid(True, linestyle='--', alpha=0.7)
    plt.legend(fontsize=10)
    plt.tight_layout()

    plt.savefig(output_png, dpi=300)
    print(f"Saved visualization plot to: {os.path.abspath(output_png)}")

if __name__ == "__main__":
    main()

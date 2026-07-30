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
    t_start = None
    t_end = None

    with open(csv_filepath, mode='r', newline='') as f:
        reader = csv.DictReader(f)
        for row in reader:
            cat_idx = int(row['category_index'])
            ts = float(row.get('bucket_timestamp_ms', row.get('start_timestamp_ms', 0.0)))
            lat = float(row.get('avg_latency_ms', row.get('latency_ms', 0.0)))

            if 't_start_ms' in row:
                t_start = float(row['t_start_ms'])
            if 't_end_ms' in row:
                t_end = float(row['t_end_ms'])

            if cat_idx not in categories_data:
                categories_data[cat_idx] = {'ts': [], 'latencies': []}

            categories_data[cat_idx]['ts'].append(ts)
            categories_data[cat_idx]['latencies'].append(lat)

    plt.figure(figsize=(12, 7))
    colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

    for cat_idx, data in sorted(categories_data.items()):
        color = colors[cat_idx % len(colors)]
        t = np.array(data['ts'])
        y = np.array(data['latencies'])

        if len(t) == 0:
            continue

        # Plot 100ms bucket averages as a line with markers
        plt.plot(t, y, color=color, alpha=0.8, linewidth=1.5, marker='o', markersize=3, label=f'Cat #{cat_idx} 100ms Avg Latency')

        # Fit trendline only between t_start and t_end if available
        if t_start is not None and t_end is not None:
            valid_mask = (t >= t_start) & (t <= t_end)
            t_valid = t[valid_mask]
            y_valid = y[valid_mask]
        else:
            t_valid = t
            y_valid = y

        if len(t_valid) >= 2:
            slope, intercept = np.polyfit(t_valid, y_valid, 1)
            t_trend = np.linspace(t_valid[0], t_valid[-1], 100)
            trendline = slope * t_trend + intercept
            plt.plot(t_trend, trendline, color=color, linestyle='--', linewidth=2.5, label=f'Cat #{cat_idx} Fitted Trend (slope={slope:.4f})')

    # Mark t_start and t_end lines if available
    if t_start is not None:
        plt.axvline(x=t_start, color='red', linestyle='--', linewidth=1.5, label=f'T_start ({t_start:.1f} ms)')
    if t_end is not None:
        plt.axvline(x=t_end, color='purple', linestyle='--', linewidth=1.5, label=f'T_end ({t_end:.1f} ms)')

    plt.title('2PL Simulation: 100ms Bucket Average Latencies & Trend Analysis', fontsize=14, fontweight='bold')
    plt.xlabel('Timestamp (ms)', fontsize=12)
    plt.ylabel('Average Latency (ms)', fontsize=12)
    plt.grid(True, linestyle='--', alpha=0.7)
    plt.legend(fontsize=10)
    plt.tight_layout()

    plt.savefig(output_png, dpi=300)
    print(f"Saved visualization plot to: {os.path.abspath(output_png)}")

if __name__ == "__main__":
    main()

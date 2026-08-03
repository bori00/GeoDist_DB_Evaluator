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
            abort_rate = float(row.get('abort_rate', 0.0))

            if 't_start_ms' in row:
                t_start = float(row['t_start_ms'])
            if 't_end_ms' in row:
                t_end = float(row['t_end_ms'])

            if cat_idx not in categories_data:
                categories_data[cat_idx] = {'ts': [], 'latencies': [], 'abort_rates': []}

            categories_data[cat_idx]['ts'].append(ts)
            categories_data[cat_idx]['latencies'].append(lat)
            categories_data[cat_idx]['abort_rates'].append(abort_rate)

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(12, 10), sharex=True)
    colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

    for cat_idx, data in sorted(categories_data.items()):
        color = colors[cat_idx % len(colors)]
        t = np.array(data['ts'])
        y_lat = np.array(data['latencies'])
        y_abort = np.array(data['abort_rates'])

        if len(t) == 0:
            continue

        # Subplot 1: Latency
        ax1.plot(t, y_lat, color=color, alpha=0.8, linewidth=1.5, marker='o', markersize=3, label=f'Cat #{cat_idx} 100ms Avg Latency')

        # Subplot 2: Abort Rate
        ax2.plot(t, y_abort * 100.0, color=color, alpha=0.8, linewidth=1.5, marker='s', markersize=3, label=f'Cat #{cat_idx} 100ms Abort Rate (%)')

        # Fit trendlines only between t_start and t_end if available
        if t_start is not None and t_end is not None:
            valid_mask = (t >= t_start) & (t <= t_end)
            t_valid = t[valid_mask]
            y_lat_valid = y_lat[valid_mask]
            y_abort_valid = y_abort[valid_mask] * 100.0
        else:
            t_valid = t
            y_lat_valid = y_lat
            y_abort_valid = y_abort * 100.0

        if len(t_valid) >= 2:
            # Latency trendline
            slope_lat, int_lat = np.polyfit(t_valid, y_lat_valid, 1)
            t_trend = np.linspace(t_valid[0], t_valid[-1], 100)
            trend_lat = slope_lat * t_trend + int_lat
            ax1.plot(t_trend, trend_lat, color=color, linestyle='--', linewidth=2.5, label=f'Cat #{cat_idx} Latency Trend (slope={slope_lat:.4f})')

            # Abort rate trendline
            slope_ab, int_ab = np.polyfit(t_valid, y_abort_valid, 1)
            trend_ab = slope_ab * t_trend + int_ab
            ax2.plot(t_trend, trend_ab, color=color, linestyle='--', linewidth=2.5, label=f'Cat #{cat_idx} Abort Rate Trend (slope={slope_ab:.4f})')

    # Vertical lines for t_start and t_end
    if t_start is not None:
        ax1.axvline(x=t_start, color='red', linestyle='--', linewidth=1.5, label=f'T_start ({t_start:.1f} ms)')
        ax2.axvline(x=t_start, color='red', linestyle='--', linewidth=1.5)
    if t_end is not None:
        ax1.axvline(x=t_end, color='purple', linestyle='--', linewidth=1.5, label=f'T_end ({t_end:.1f} ms)')
        ax2.axvline(x=t_end, color='purple', linestyle='--', linewidth=1.5)

    ax1.set_title('2PL Simulation: 100ms Bucket Average Latencies & Trend', fontsize=13, fontweight='bold')
    ax1.set_ylabel('Average Latency (ms)', fontsize=11)
    ax1.grid(True, linestyle='--', alpha=0.7)
    ax1.legend(fontsize=9)

    ax2.set_title('2PL Simulation: 100ms Bucket Abort Rates (%) & Trend', fontsize=13, fontweight='bold')
    ax2.set_xlabel('Timestamp (ms)', fontsize=11)
    ax2.set_ylabel('Abort Rate (%)', fontsize=11)
    ax2.grid(True, linestyle='--', alpha=0.7)
    ax2.legend(fontsize=9)

    plt.tight_layout()
    plt.savefig(output_png, dpi=300)
    print(f"Saved visualization plot to: {os.path.abspath(output_png)}")

if __name__ == "__main__":
    main()

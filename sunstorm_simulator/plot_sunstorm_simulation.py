#!/usr/bin/env python3
import sys
import os
import csv
import matplotlib.pyplot as plt
import numpy as np

def main():
    if len(sys.argv) < 2:
        print("Usage: python3 plot_sunstorm_simulation.py <csv_filepath> [output_png_filepath] [workload_name]")
        sys.exit(1)

    csv_filepath = sys.argv[1]
    output_png = sys.argv[2] if len(sys.argv) > 2 else "sunstorm_simulation_plot.png"
    workload_name = sys.argv[3] if len(sys.argv) > 3 else os.path.basename(csv_filepath)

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
            ts = float(row.get('bucket_timestamp_ms', 0.0))
            abort_rate = float(row.get('abort_rate', 0.0))

            if 't_start_ms' in row and row['t_start_ms']:
                t_start = float(row['t_start_ms'])
            if 't_end_ms' in row and row['t_end_ms']:
                t_end = float(row['t_end_ms'])

            if cat_idx not in categories_data:
                categories_data[cat_idx] = {'ts': [], 'abort_rates': []}

            categories_data[cat_idx]['ts'].append(ts)
            categories_data[cat_idx]['abort_rates'].append(abort_rate)

    fig, ax = plt.subplots(figsize=(10, 6))
    colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

    for cat_idx, data in sorted(categories_data.items()):
        color = colors[cat_idx % len(colors)]
        t = np.array(data['ts'])
        y_abort = np.array(data['abort_rates']) * 100.0

        if len(t) == 0:
            continue

        # Plot 100ms bucket abort rates (%)
        ax.plot(t, y_abort, color=color, alpha=0.8, linewidth=1.5, marker='s', markersize=3, label=f'Cat #{cat_idx} 100ms Abort Rate (%)')

        # Fit trendlines only between t_start and t_end if available
        if t_start is not None and t_end is not None:
            valid_mask = (t >= t_start) & (t <= t_end)
            t_valid = t[valid_mask]
            y_abort_valid = y_abort[valid_mask]
        else:
            t_valid = t
            y_abort_valid = y_abort

        if len(t_valid) >= 2:
            slope_ab, int_ab = np.polyfit(t_valid, y_abort_valid, 1)
            t_trend = np.linspace(t_valid[0], t_valid[-1], 100)
            trend_ab = slope_ab * t_trend + int_ab
            ax.plot(t_trend, trend_ab, color=color, linestyle='--', linewidth=2.0, label=f'Cat #{cat_idx} Abort Rate Trend (slope={slope_ab:.4f})')

    # Vertical lines for t_start and t_end
    if t_start is not None:
        ax.axvline(x=t_start, color='red', linestyle='--', linewidth=1.5, label=f'T_start ({t_start:.1f} ms)')
    if t_end is not None:
        ax.axvline(x=t_end, color='purple', linestyle='--', linewidth=1.5, label=f'T_end ({t_end:.1f} ms)')

    ax.set_title(f'SunStorm Simulation: 1st Attempt Abort Rates (%) - {workload_name}', fontsize=12, fontweight='bold')
    ax.set_xlabel('Timestamp (ms)', fontsize=11)
    ax.set_ylabel('1st Attempt Abort Rate (%)', fontsize=11)
    ax.grid(True, linestyle='--', alpha=0.7)
    ax.legend(fontsize=9, loc='upper left')

    plt.tight_layout()
    plt.savefig(output_png, dpi=150)
    plt.close()
    print(f"Plot saved to {output_png}")

if __name__ == '__main__':
    main()

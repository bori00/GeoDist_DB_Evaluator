#!/usr/bin/env python3
"""Per-region clock samples over time, for 2PL (TrueTime epsilon) and Cockroach (clock error).

Reads the trace a run writes under --plot-clock-samples ("time_ms,region_id,value_ms", one row
per sample) and draws one line per region. Every sample is plotted: the point of the plot is to
show the shape of the process -- Spanner's sawtooth, Cockroach's mean-reverting walk -- so
thinning the series would hide exactly what is being inspected.

Usage:
    plot_clock_samples.py <csv> <output_png> [workload_name] [--value-label TEXT]
"""

import argparse
import csv
import os
import sys
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


def read_series(csv_filepath):
    """{region_id: ([time_ms], [value_ms])}, each series in time order."""
    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)
    per_region = defaultdict(list)
    with open(csv_filepath, 'r', encoding='utf-8', newline='') as f:
        for row in csv.DictReader(f):
            try:
                per_region[int(row['region_id'])].append(
                    (float(row['time_ms']), float(row['value_ms'])))
            except (TypeError, ValueError, KeyError):
                continue
    series = {}
    for region, points in per_region.items():
        points.sort(key=lambda p: p[0])
        series[region] = ([p[0] for p in points], [p[1] for p in points])
    return series


def plot(series, output_png, workload_name, value_label):
    fig, ax = plt.subplots(figsize=(14, 6))
    cmap = plt.get_cmap('tab10' if len(series) <= 10 else 'tab20')
    for i, region in enumerate(sorted(series)):
        times, values = series[region]
        ax.plot(times, values, color=cmap(i % cmap.N), linewidth=0.9,
                marker='.', markersize=2.0, linestyle='-',
                label=f"Region {region} ({len(times)} samples)")

    ax.set_xlabel("Simulation time (ms)")
    ax.set_ylabel(value_label)
    title = "Clock samples per region"
    if workload_name:
        title += f" -- {workload_name}"
    ax.set_title(title)
    ax.grid(True, alpha=0.3)
    # A signed process straddles zero; a non-negative one (Spanner's epsilon) does not, so the
    # zero line is only drawn when it is actually inside the data.
    lo, hi = min(min(v) for _, v in series.values()), max(max(v) for _, v in series.values())
    if lo < 0.0 < hi:
        ax.axhline(0.0, color='black', linewidth=0.8, alpha=0.5)
    ax.legend(loc='upper right', fontsize=8, ncol=max(1, len(series) // 6))

    fig.tight_layout()
    fig.savefig(output_png, dpi=150)
    plt.close(fig)
    print(f"Clock sample plot saved to {output_png}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv')
    parser.add_argument('output_png')
    parser.add_argument('workload_name', nargs='?', default='')
    parser.add_argument('--value-label', default='Clock sample (ms)')
    args = parser.parse_args()

    series = read_series(args.csv)
    if not series:
        print(f"Error: no clock samples found in '{args.csv}'.")
        sys.exit(1)
    plot(series, args.output_png, args.workload_name, args.value_label)


if __name__ == '__main__':
    main()

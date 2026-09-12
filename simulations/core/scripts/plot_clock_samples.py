#!/usr/bin/env python3
"""Per-region clock samples over time: 2PL's TrueTime epsilon, Cockroach's clock error, and DSQL's
uncertainty and error.

Reads the trace a run writes under --plot-clock-samples ("time_ms,region_id,value_ms", one row
per sample) and draws one line per region. A trace with a fourth "series" column (DSQL) logs
several quantities; each gets its own panel, stacked over a shared time axis and labelled with
the series name. Every sample is plotted: the point of the plot is to show the shape of the
process -- the sawtooths, Cockroach's mean-reverting walk -- so thinning the series would hide
exactly what is being inspected.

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


def read_series(csv_filepath, value_label):
    """[(label, {region_id: ([time_ms], [value_ms])})], one entry per series in order of first
    appearance, each region's samples in time order. A trace without a "series" column is one
    series, labelled @p value_label."""
    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)
    per_series = {}
    with open(csv_filepath, 'r', encoding='utf-8', newline='') as f:
        for row in csv.DictReader(f):
            try:
                point = (float(row['time_ms']), float(row['value_ms']))
                region = int(row['region_id'])
            except (TypeError, ValueError, KeyError):
                continue
            label = row.get('series') or value_label
            per_series.setdefault(label, defaultdict(list))[region].append(point)
    result = []
    for label, per_region in per_series.items():
        series = {}
        for region, points in per_region.items():
            points.sort(key=lambda p: p[0])
            series[region] = ([p[0] for p in points], [p[1] for p in points])
        result.append((label, series))
    return result


def plot_panel(ax, series, value_label):
    cmap = plt.get_cmap('tab10' if len(series) <= 10 else 'tab20')
    for i, region in enumerate(sorted(series)):
        times, values = series[region]
        ax.plot(times, values, color=cmap(i % cmap.N), linewidth=0.9,
                marker='.', markersize=2.0, linestyle='-',
                label=f"Region {region} ({len(times)} samples)")
    ax.set_ylabel(value_label)
    ax.grid(True, alpha=0.3)
    # A signed process straddles zero; a non-negative one (an epsilon) does not, so the zero line
    # is only drawn when it is actually inside the data.
    lo, hi = min(min(v) for _, v in series.values()), max(max(v) for _, v in series.values())
    if lo < 0.0 < hi:
        ax.axhline(0.0, color='black', linewidth=0.8, alpha=0.5)
    ax.legend(loc='upper right', fontsize=8, ncol=max(1, len(series) // 6))


def plot(panels, output_png, workload_name):
    fig, axes = plt.subplots(len(panels), 1, figsize=(14, 6 if len(panels) == 1 else 4 * len(panels)),
                             sharex=True, squeeze=False)
    for ax, (label, series) in zip(axes[:, 0], panels):
        plot_panel(ax, series, label)
    axes[-1, 0].set_xlabel("Simulation time (ms)")
    title = "Clock samples per region"
    if workload_name:
        title += f" -- {workload_name}"
    axes[0, 0].set_title(title)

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

    panels = read_series(args.csv, args.value_label)
    if not panels:
        print(f"Error: no clock samples found in '{args.csv}'.")
        sys.exit(1)
    plot(panels, args.output_png, args.workload_name)


if __name__ == '__main__':
    main()

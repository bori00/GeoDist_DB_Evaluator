#!/usr/bin/env python3
"""Lock waiting-queue depth over time, one line per metric.

Shared by the 2PL (Spanner) and Cockroach simulators: both sample their per-lock waiting queues on
the same fixed grid and write the same columns, so the plot is protocol-agnostic and only the
heading differs.

Reads the CSV a run writes under --export-waiting-queue-stats:

    workload,time_ms,total_locks,locks_with_waiters,total_waiting_txns,avg,p90,p99,p100

The file ends with two whole-run reduction rows carrying AVG and MAX in the time column instead of
a timestamp. They are not part of the series and are skipped here by the same parse that rejects
any unreadable row.

The depth metrics (avg/p90/p99/p100) are taken over every lock in the database, uncontended ones
included, so on a workload that contends on a handful of keys only p100 moves and the rest sit at
zero. `locks_with_waiters` is drawn alongside for exactly that case -- but on a second axis, since
it counts locks rather than waiters per lock and typically runs orders of magnitude larger, which
would flatten the depth metrics into the baseline.

Usage:
    plot_waiting_queue.py <csv> <output_png> [workload_name] [--protocol TEXT]
"""

import argparse
import csv
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

# One fixed colour per metric, so plots from different runs stay comparable at a glance.
#
# Width and dash pattern matter as much as colour here: on a workload that contends on a handful
# of keys, avg/p90/p99 are all exactly 0 and would otherwise stack invisibly on top of one another
# and on the axis itself. Drawn widest-first with distinct dashes, coincident lines show as
# concentric bands with the narrower ones on top, so every series stays readable at 0.
METRICS = [
    ('p100', '#d62728', 'solid',       6.0),
    ('p99',  '#ff7f0e', (0, (8, 3)),   4.2),
    ('p90',  '#2ca02c', (0, (3, 3)),   2.6),
    ('avg',  '#1f77b4', 'solid',       1.2),
]


def read_series(csv_filepath):
    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)
    times, series, locks = [], {name: [] for name, *_ in METRICS}, []
    with open(csv_filepath, 'r', encoding='utf-8', newline='') as f:
        for row in csv.DictReader(f):
            try:
                t = float(row['time_ms'])
                values = {name: float(row[name]) for name, *_ in METRICS}
                n_locks = float(row['locks_with_waiters'])
            except (TypeError, ValueError, KeyError):
                # Also how the trailing AVG/MAX summary rows are dropped: their time column is a
                # label, not a number.
                continue
            times.append(t)
            locks.append(n_locks)
            for name, v in values.items():
                series[name].append(v)
    return times, series, locks


def plot(times, series, locks, output_png, workload_name, protocol):
    fig, ax = plt.subplots(figsize=(14, 6))
    for name, colour, dashes, width in METRICS:
        values = series[name]
        # Say so in the legend rather than leaving the reader to wonder whether a flat line at the
        # bottom is data or a series that failed to plot.
        label = name if any(v != 0.0 for v in values) else f"{name} (0 throughout)"
        ax.plot(times, values, color=colour, linewidth=width, linestyle=dashes,
                solid_capstyle='butt', label=label)

    ax.set_xlabel("Simulation time (ms)")
    ax.set_ylabel("Waiting transactions per lock")
    ax.grid(True, alpha=0.3)

    # Headroom below zero so a series sitting at 0 is drawn clear of the axis spine instead of
    # being swallowed by it.
    top = max((max(series[name]) for name, *_ in METRICS), default=0.0)
    ax.set_ylim(bottom=-0.04 * top if top > 0.0 else -0.04, top=top * 1.08 if top > 0.0 else 1.0)
    ax.axhline(0.0, color='black', linewidth=0.6, alpha=0.25)

    ax2 = ax.twinx()
    ax2.plot(times, locks, color='#9467bd', linewidth=1.0, linestyle='--', alpha=0.7,
             label='locks with waiters')
    ax2.set_ylabel("Locks with waiters")
    ax2.set_ylim(bottom=0)

    title = "Lock waiting queue depth"
    if protocol:
        title += f" --- {protocol}"
    if workload_name:
        title += f" --- {workload_name}"
    ax.set_title(title)

    handles, labels = ax.get_legend_handles_labels()
    h2, l2 = ax2.get_legend_handles_labels()
    ax.legend(handles + h2, labels + l2, loc='upper left', fontsize=9)

    fig.tight_layout()
    fig.savefig(output_png, dpi=150)
    plt.close(fig)
    print(f"Waiting queue plot saved to {output_png}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv')
    parser.add_argument('output_png')
    parser.add_argument('workload_name', nargs='?', default='')
    parser.add_argument('--protocol', default='')
    args = parser.parse_args()

    times, series, locks = read_series(args.csv)
    if not times:
        print(f"Error: no waiting queue samples found in '{args.csv}'.")
        sys.exit(1)
    plot(times, series, locks, args.output_png, args.workload_name, args.protocol)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
import sys
import os
import csv
import matplotlib.pyplot as plt
from collections import defaultdict

if len(sys.argv) < 3:
    print("Usage: plot_workload.py <csv_filepath> <output_plot_path> [workload_name]")
    sys.exit(1)

csv_filepath = sys.argv[1]
output_plot_path = sys.argv[2]
workload_name = sys.argv[3] if len(sys.argv) > 3 else "CockroachDB Workload"

lat_data = defaultdict(list)
abort_data = defaultdict(list)
tp_data = defaultdict(list)

t_start = None
t_end = None
t_completed_up_to = None
t_resolved_up_to = None
expected_total_tp = None

if not os.path.exists(csv_filepath):
    print(f"Error: CSV file not found: {csv_filepath}")
    sys.exit(1)

with open(csv_filepath, 'r', encoding='utf-8') as f:
    reader = csv.DictReader(f)
    for row in reader:
        cat = row['category_index']
        ts = float(row['bucket_timestamp_ms'])
        lat = float(row['avg_latency_ms'])
        ab = float(row['abort_rate'])
        tp = float(row['throughput_txn_per_sec'])
        if t_start is None and row.get('t_start_ms') and row.get('t_end_ms'):
            t_start = float(row['t_start_ms'])
            t_end = float(row['t_end_ms'])
        if t_completed_up_to is None and row.get('t_completed_up_to_ms'):
            t_completed_up_to = float(row['t_completed_up_to_ms'])
        if t_resolved_up_to is None and row.get('t_resolved_up_to_ms'):
            t_resolved_up_to = float(row['t_resolved_up_to_ms'])
        if expected_total_tp is None and 'expected_total_throughput_txn_per_sec' in row and row['expected_total_throughput_txn_per_sec']:
            expected_total_tp = float(row['expected_total_throughput_txn_per_sec'])

        if cat != 'total':
            lat_data[cat].append((ts, lat))
            abort_data[cat].append((ts, ab))

        if tp >= 0.0:
            tp_data[cat].append((ts, tp))

fig, (ax1, ax2, ax3) = plt.subplots(3, 1, figsize=(11, 11), sharex=True)

colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

# 1. Average Latency Over Time
for cat, pts in sorted(lat_data.items()):
    pts.sort(key=lambda x: x[0])
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    color = colors[int(cat) % len(colors)] if cat.isdigit() else None
    ax1.plot(xs, ys, label=f"Category {cat}", color=color, linewidth=1.5)

ax1.set_ylabel("Avg Latency (ms)", fontsize=11)
ax1.set_title(f"CockroachDB Simulation Analysis: {workload_name}", fontsize=13, fontweight='bold')
ax1.grid(True, linestyle=':', alpha=0.6)
ax1.legend(loc='upper right')

# 2. Abort Rate Over Time
for cat, pts in sorted(abort_data.items()):
    pts.sort(key=lambda x: x[0])
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    color = colors[int(cat) % len(colors)] if cat.isdigit() else None
    ax2.plot(xs, ys, label=f"Category {cat}", color=color, linewidth=1.5)

ax2.set_ylabel("1st-Attempt Abort Rate", fontsize=11)
ax2.grid(True, linestyle=':', alpha=0.6)
ax2.legend(loc='upper right')

# 3. Throughput Over Time
for cat, pts in sorted(tp_data.items()):
    pts.sort(key=lambda x: x[0])
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    if cat == 'total':
        ax3.plot(xs, ys, label="Total Throughput", color='black', linewidth=2.0, linestyle='-')
    else:
        color = colors[int(cat) % len(colors)] if cat.isdigit() else None
        ax3.plot(xs, ys, label=f"Category {cat}", color=color, linewidth=1.5)

if expected_total_tp is not None and expected_total_tp > 0:
    ax3.axhline(y=expected_total_tp, color='gray', linestyle=':', linewidth=1.5, label=f"Expected Total ({expected_total_tp:.1f} txns/s)")

ax3.set_xlabel("Simulation Time (ms)", fontsize=11)
ax3.set_ylabel("Throughput (txns/sec)", fontsize=11)
ax3.grid(True, linestyle=':', alpha=0.6)
ax3.legend(loc='upper right')

# Vertical line milestones
vlines_spec = []
if t_start is not None:
    vlines_spec.append((t_start, 'red', '--', f't_start ({t_start:.1f} ms): Window Start'))
if t_end is not None:
    vlines_spec.append((t_end, 'purple', '--', f't_end ({t_end:.1f} ms): Window End'))
if t_completed_up_to is not None and t_completed_up_to > 0:
    vlines_spec.append((t_completed_up_to, 'green', '-.', f'T_completed_up_to ({t_completed_up_to:.1f} ms): All Dispatched Txns Committed'))
if t_resolved_up_to is not None and t_resolved_up_to > 0:
    vlines_spec.append((t_resolved_up_to, 'darkcyan', ':', f'T_resolved_up_to ({t_resolved_up_to:.1f} ms): All 1st Attempts Resolved'))

for ax in (ax1, ax2, ax3):
    ax.set_xlim(left=0)
    ax.set_ylim(bottom=0)
    for ts, color, linestyle, label in vlines_spec:
        ax.axvline(x=ts, color=color, linestyle=linestyle, linewidth=1.8)

# Dedicated legend for milestone vertical lines placed OUTSIDE below the subplots
if vlines_spec:
    vline_handles = [plt.Line2D([0], [0], color=color, linestyle=linestyle, linewidth=1.8, label=label)
                     for ts, color, linestyle, label in vlines_spec]
    fig.legend(handles=vline_handles,
               loc='lower center',
               bbox_to_anchor=(0.5, 0.01),
               ncol=2,
               fontsize=9,
               frameon=True,
               title="Time Milestones & Boundaries",
               title_fontsize=10)

plt.tight_layout(rect=[0, 0.07, 1, 0.98])
os.makedirs(os.path.dirname(os.path.abspath(output_plot_path)), exist_ok=True)
plt.savefig(output_plot_path, dpi=300)
plt.close()
print(f"Generated plot with outside milestones legend: {output_plot_path}")

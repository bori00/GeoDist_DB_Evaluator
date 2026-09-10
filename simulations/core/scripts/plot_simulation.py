#!/usr/bin/env python3
"""Unified plotting for all five simulators.

Replaces plot_workload.py (2PL, Cockroach) and plot_{dsql,ssi,sunstorm}_simulation.py.

Two layouts, because the families genuinely plot different things:

  family_a  3 stacked panels -- avg latency, 1st-attempt abort rate (fraction),
            throughput -- plus time-milestone vertical lines in a figure-level
            legend below. Used by 2PL and Cockroach, whose plot_data.csv carries
            throughput and the t_completed/t_resolved milestones.

  family_b  1 panel -- 1st-attempt abort rate as a percentage, with per-category
            least-squares trend lines fitted inside [t_start, t_end] and the slope
            in the legend. Used by DSQL, SSI and Sunstorm, whose plot_data.csv has
            no throughput columns.

Usage:
    plot_simulation.py <csv> <output_png> [workload_name]
                       [--layout family_a|family_b]
                       [--title-prefix TEXT]   # family_a heading
                       [--protocol TEXT]       # family_b heading
"""

import argparse
import os
import sys
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

COLORS = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']


def color_for(cat):
    """Category colour, matching the original per-family cycling."""
    if isinstance(cat, str):
        return COLORS[int(cat) % len(COLORS)] if cat.isdigit() else None
    return COLORS[cat % len(COLORS)]


def read_rows(csv_filepath):
    import csv
    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)
    with open(csv_filepath, 'r', encoding='utf-8', newline='') as f:
        return list(csv.DictReader(f))


def settled_throughput(rows, t_start, t_end):
    """Mean of the total committed series over the decision window.

    For a THROUGHPUT_UNFULFILLED run this is the level the rate settled at -- the number the
    verdict was actually taken on. Worth drawing, because a series oscillating around 960 with
    peaks that graze the 1000 target reads by eye as though it reached it.
    """
    if t_start is None or t_end is None:
        return None
    vals = []
    for row in rows:
        if row.get('category_index') != 'total':
            continue
        raw = row.get('throughput_txn_per_sec', '')
        if raw in (None, ''):
            continue
        ts = float(row.get('bucket_timestamp_ms', 0.0))
        if t_start <= ts <= t_end:
            vals.append(float(raw))
    return sum(vals) / len(vals) if vals else None


def status_of(rows):
    for row in rows:
        st = row.get('status', '')
        if st not in (None, ''):
            return st
    return ''


def draw_settled_line(ax, rows, t_start, t_end, target):
    """Horizontal line at the settled rate, for runs stopped as THROUGHPUT_UNFULFILLED."""
    if status_of(rows) != 'THROUGHPUT_UNFULFILLED':
        return
    settled = settled_throughput(rows, t_start, t_end)
    if settled is None:
        return
    pct = (100.0 * settled / target) if target else 0.0
    ax.axhline(y=settled, color='darkorange', linestyle='--', linewidth=1.8,
               label=f'Settled at {settled:.1f} txn/s ({pct:.1f}% of target)')


def read_milestones(rows):
    """First non-empty value of each window/milestone column."""
    out = {'t_start': None, 't_end': None, 't_completed': None, 't_resolved': None}
    keys = {'t_start': 't_start_ms', 't_end': 't_end_ms',
            't_completed': 't_completed_up_to_ms', 't_resolved': 't_resolved_up_to_ms'}
    for row in rows:
        for name, col in keys.items():
            if out[name] is None and row.get(col):
                out[name] = float(row[col])
    return out


# ---------------------------------------------------------------------------
# family_a: 2PL and Cockroach
# ---------------------------------------------------------------------------

def plot_family_a(rows, output_plot_path, workload_name, title_prefix):
    lat_data = defaultdict(list)
    abort_data = defaultdict(list)
    tp_data = defaultdict(list)
    shortfall_data = []
    expected_total_tp = None

    for row in rows:
        cat = row['category_index']
        ts = float(row['bucket_timestamp_ms'])
        lat = float(row['avg_latency_ms'])
        ab = float(row['abort_rate'])
        tp = float(row['throughput_txn_per_sec'])
        sf_raw = row.get('throughput_shortfall_pct', '')

        if expected_total_tp is None and row.get('expected_total_throughput_txn_per_sec'):
            expected_total_tp = float(row['expected_total_throughput_txn_per_sec'])

        if cat != 'total':
            lat_data[cat].append((ts, lat))
            abort_data[cat].append((ts, ab))

        # Every bucket carries a throughput now, whatever the run's outcome.
        tp_data[cat].append((ts, tp))
        if cat == 'total' and sf_raw not in (None, ''):
            shortfall_data.append((ts, float(sf_raw)))

    m = read_milestones(rows)

    fig, (ax1, ax2, ax3) = plt.subplots(3, 1, figsize=(11, 11), sharex=True)

    # 1. Average Latency Over Time
    for cat, pts in sorted(lat_data.items()):
        pts.sort(key=lambda x: x[0])
        ax1.plot([p[0] for p in pts], [p[1] for p in pts],
                 label=f"Category {cat}", color=color_for(cat), linewidth=1.5)
    ax1.set_ylabel("Avg Latency (ms)", fontsize=11)
    ax1.set_title(f"{title_prefix}: {workload_name}", fontsize=13, fontweight='bold')
    ax1.grid(True, linestyle=':', alpha=0.6)
    ax1.legend(loc='upper right')

    # 2. Abort Rate Over Time
    for cat, pts in sorted(abort_data.items()):
        pts.sort(key=lambda x: x[0])
        ax2.plot([p[0] for p in pts], [p[1] for p in pts],
                 label=f"Category {cat}", color=color_for(cat), linewidth=1.5)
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
            ax3.plot(xs, ys, label=f"Category {cat}", color=color_for(cat), linewidth=1.5)

    if expected_total_tp is not None and expected_total_tp > 0:
        ax3.axhline(y=expected_total_tp, color='gray', linestyle=':', linewidth=1.5,
                    label=f"Expected Total ({expected_total_tp:.1f} txns/s)")
    draw_settled_line(ax3, rows, m['t_start'], m['t_end'], expected_total_tp)

    ax3_pct = ax3.twinx()
    if shortfall_data:
        shortfall_data.sort(key=lambda x: x[0])
        ax3_pct.plot([p[0] for p in shortfall_data], [p[1] for p in shortfall_data],
                     color='crimson', alpha=0.7, linewidth=1.2, linestyle='-.',
                     label='Total shortfall vs target (%)')
    ax3_pct.set_ylabel("Shortfall vs target (%)", fontsize=11, color='crimson')
    ax3_pct.tick_params(axis='y', labelcolor='crimson')
    ax3_pct.axhline(y=0.0, color='crimson', linestyle=':', linewidth=0.8, alpha=0.5)

    ax3.set_xlabel("Simulation Time (ms)", fontsize=11)
    ax3.set_ylabel("Throughput (txns/sec)", fontsize=11)
    ax3.grid(True, linestyle=':', alpha=0.6)
    h3, l3 = ax3.get_legend_handles_labels()
    h3p, l3p = ax3_pct.get_legend_handles_labels()
    ax3.legend(h3 + h3p, l3 + l3p, loc='upper right', fontsize=8)

    # Vertical line milestones
    vlines_spec = []
    if m['t_start'] is not None:
        vlines_spec.append((m['t_start'], 'red', '--', f"t_start ({m['t_start']:.1f} ms): Window Start"))
    if m['t_end'] is not None:
        vlines_spec.append((m['t_end'], 'purple', '--', f"t_end ({m['t_end']:.1f} ms): Window End"))
    if m['t_completed'] is not None and m['t_completed'] > 0:
        vlines_spec.append((m['t_completed'], 'green', '-.',
                            f"T_completed_up_to ({m['t_completed']:.1f} ms): All Dispatched Txns Committed"))
    if m['t_resolved'] is not None and m['t_resolved'] > 0:
        vlines_spec.append((m['t_resolved'], 'darkcyan', ':',
                            f"T_resolved_up_to ({m['t_resolved']:.1f} ms): All 1st Attempts Resolved"))

    for ax in (ax1, ax2, ax3):
        ax.set_xlim(left=0)
        ax.set_ylim(bottom=0)
        for ts, color, linestyle, _label in vlines_spec:
            ax.axvline(x=ts, color=color, linestyle=linestyle, linewidth=1.8)

    # Dedicated legend for milestone vertical lines placed OUTSIDE below the subplots
    if vlines_spec:
        vline_handles = [plt.Line2D([0], [0], color=color, linestyle=linestyle, linewidth=1.8, label=label)
                         for _ts, color, linestyle, label in vlines_spec]
        fig.legend(handles=vline_handles,
                   loc='lower center',
                   bbox_to_anchor=(0.5, 0.01),
                   ncol=2,
                   fontsize=9,
                   frameon=True,
                   title="Time Milestones & Boundaries",
                   title_fontsize=10)

    plt.tight_layout(rect=[0, 0.07, 1, 0.98])
    ensure_parent_dir(output_plot_path)
    plt.savefig(output_plot_path, dpi=300)
    plt.close()


# ---------------------------------------------------------------------------
# family_b: DSQL, SSI, Sunstorm
# ---------------------------------------------------------------------------

def plot_family_b(rows, output_png, workload_name, protocol):
    categories_data = {}
    throughput_data = {}
    expected_total_tp = None

    for row in rows:
        cat = row['category_index']
        ts = float(row.get('bucket_timestamp_ms', 0.0))

        # Throughput is emitted for every bucket, including empty ones; the abort rate only
        # where the bucket held a first attempt, so it is blank elsewhere.
        tp_raw = row.get('throughput_txn_per_sec', '')
        if tp_raw not in (None, ''):
            d = throughput_data.setdefault(cat, {'ts': [], 'tp': [], 'shortfall': []})
            d['ts'].append(ts)
            d['tp'].append(float(tp_raw))
            sf = row.get('throughput_shortfall_pct', '')
            d['shortfall'].append(float(sf) if sf not in (None, '') else float('nan'))

        if cat == 'total':
            exp = row.get('expected_throughput_txn_per_sec', '')
            if exp not in (None, '') and expected_total_tp is None:
                expected_total_tp = float(exp)
            continue

        abort_raw = row.get('abort_rate', '')
        if abort_raw in (None, ''):
            continue
        cat_idx = int(cat)
        categories_data.setdefault(cat_idx, {'ts': [], 'abort_rates': []})
        categories_data[cat_idx]['ts'].append(ts)
        categories_data[cat_idx]['abort_rates'].append(float(abort_raw))

    m = read_milestones(rows)
    t_start, t_end = m['t_start'], m['t_end']

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(11, 10), sharex=True)

    # --- abort rates (unchanged) ---
    for cat_idx, data in sorted(categories_data.items()):
        color = color_for(cat_idx)
        t = np.array(data['ts'])
        y_abort = np.array(data['abort_rates']) * 100.0
        if len(t) == 0:
            continue

        ax1.plot(t, y_abort, color=color, alpha=0.8, linewidth=1.5, marker='s', markersize=3,
                 label=f'Cat #{cat_idx} 100ms Abort Rate (%)')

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
            ax1.plot(t_trend, slope_ab * t_trend + int_ab, color=color, linestyle='--', linewidth=2.0,
                     label=f'Cat #{cat_idx} Abort Rate Trend (slope={slope_ab:.4f})')

    # --- committed throughput, per category and total, plus the shortfall against target ---
    for cat in sorted(throughput_data.keys(), key=lambda c: (c == 'total', c)):
        data = throughput_data[cat]
        t = np.array(data['ts'])
        y_tp = np.array(data['tp'])
        if len(t) == 0:
            continue
        if cat == 'total':
            ax2.plot(t, y_tp, color='black', linewidth=2.0, label='Total committed (txn/s)')
        else:
            ax2.plot(t, y_tp, color=color_for(int(cat)), alpha=0.8, linewidth=1.2,
                     label=f'Cat #{cat} committed (txn/s)')

    if expected_total_tp is not None and expected_total_tp > 0:
        ax2.axhline(y=expected_total_tp, color='gray', linestyle=':', linewidth=1.5,
                    label=f'Target ({expected_total_tp:.1f} txn/s)')
    draw_settled_line(ax2, rows, t_start, t_end, expected_total_tp)

    ax2_pct = ax2.twinx()
    if 'total' in throughput_data:
        d = throughput_data['total']
        ax2_pct.plot(np.array(d['ts']), np.array(d['shortfall']), color='crimson', alpha=0.7,
                     linewidth=1.2, linestyle='-.', label='Total shortfall vs target (%)')
    ax2_pct.set_ylabel('Shortfall vs target (%)', fontsize=11, color='crimson')
    ax2_pct.tick_params(axis='y', labelcolor='crimson')
    ax2_pct.axhline(y=0.0, color='crimson', linestyle=':', linewidth=0.8, alpha=0.5)

    for ax in (ax1, ax2):
        if t_start is not None:
            ax.axvline(x=t_start, color='red', linestyle='--', linewidth=1.5,
                       label=f'T_start ({t_start:.1f} ms)')
        if t_end is not None:
            ax.axvline(x=t_end, color='purple', linestyle='--', linewidth=1.5,
                       label=f'T_end ({t_end:.1f} ms)')

    ax1.set_title(f'{protocol} Simulation: 1st Attempt Abort Rates (%) - {workload_name}',
                  fontsize=12, fontweight='bold')
    ax1.set_ylabel('1st Attempt Abort Rate (%)', fontsize=11)
    ax1.grid(True, linestyle='--', alpha=0.7)
    ax1.legend(fontsize=8, loc='upper left')

    ax2.set_title('Committed Throughput per 100ms Bucket', fontsize=12, fontweight='bold')
    ax2.set_xlabel('Timestamp (ms)', fontsize=11)
    ax2.set_ylabel('Committed (txn/s)', fontsize=11)
    ax2.grid(True, linestyle='--', alpha=0.7)
    h1, l1 = ax2.get_legend_handles_labels()
    h2, l2 = ax2_pct.get_legend_handles_labels()
    ax2.legend(h1 + h2, l1 + l2, fontsize=8, loc='upper left')

    plt.tight_layout()
    ensure_parent_dir(output_png)
    plt.savefig(output_png, dpi=150)
    plt.close()


def ensure_parent_dir(path):
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)


def main():
    parser = argparse.ArgumentParser(description="Plot simulator timeline output.")
    parser.add_argument("csv_filepath")
    parser.add_argument("output_png")
    parser.add_argument("workload_name", nargs='?', default=None)
    parser.add_argument("--layout", choices=("family_a", "family_b"), default="family_a")
    parser.add_argument("--title-prefix", default="Performance Analysis",
                        help="family_a figure heading")
    parser.add_argument("--protocol", default="Simulation",
                        help="family_b protocol name in the figure heading")
    args = parser.parse_args()

    workload_name = args.workload_name or os.path.basename(args.csv_filepath)
    rows = read_rows(args.csv_filepath)

    if args.layout == "family_a":
        plot_family_a(rows, args.output_png, workload_name, args.title_prefix)
    else:
        plot_family_b(rows, args.output_png, workload_name, args.protocol)

    print(f"Generated plot: {args.output_png}")


if __name__ == '__main__':
    main()

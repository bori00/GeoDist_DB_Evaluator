#!/usr/bin/env python3
"""Aggregate simulation results across seeds.

For every results directory under the given roots that has a seed_<s>/
subdirectory for each requested seed, writes seed_avg_<s1>_<s2>_.../ with:

  <name>_avg.csv  numeric mean of latency / abort-rate columns; majority status
  <name>_sd.csv   sample standard deviation of the numeric columns; for status,
                  the number of seeds whose status differs from the majority

Averaging rules
---------------
1. Status vote (per workload)
   - ABORT_SATURATED is counted as THROUGHPUT_UNFULFILLED; the written status
     is the canonical one.
   - SIMULATION_KILLED seeds have no measurement and do not vote. A workload is
     SIMULATION_KILLED only if every seed was killed.
   - The most frequent status among the remaining seeds wins. Ties go to the
     more pessimistic one: CONVERGED < NOT_CONVERGED < SIMULATION_STOPPED <
     THROUGHPUT_UNFULFILLED.

2. Seeds used for numbers
   Latency and abort rows of a workload are averaged only over the seeds whose
   status matches the winner. A workload without a status row falls back to
   all seeds.

3. Latency kind (per seed row, from its status)
     CONVERGED                         exact
     NOT_CONVERGED, SIMULATION_STOPPED lower_bound (last window of an unsettled run)
     THROUGHPUT_UNFULFILLED            unbounded (inf)
     SIMULATION_KILLED                 unknown
   A row is also unknown, and left out of the mean, if it has no steady-state
   completions (percentiles all -1, avg 0) or its values contradict its status
   (inf for exact/lower_bound, finite for unbounded; warned on stderr).

4. Values
   - avg: arithmetic mean of each column over the used seeds; sd: sample
     standard deviation (0 if all values are equal, else inf if any is inf). Percentile columns are the
     mean of the per-seed percentiles, not a pooled percentile.
   - No used seed (e.g. all killed): avg and sd are nan, latency_kind unknown.
   - Abort files: an attempt > 1 missing in a seed that has attempt 1 counts as
     abort probability 0 for that seed.

5. Missing rows
   A row absent in some of the seeds it should be averaged over is skipped
   with a warning, unless --allow-partial is given.

Output columns
--------------
<name>_avg.csv keeps the input columns and appends:
  n_used         seeds behind the value (status: seeds agreeing with the winner)
  seed_statuses  raw per-seed statuses, e.g. NOT_CONVERGED:3;SIMULATION_KILLED:2
  latency_kind   latency files only: exact, lower_bound, unbounded or unknown
<name>_sd.csv keeps the input columns only; for status it holds the number of
seeds whose status differs from the winner.
"""

import argparse
import csv
import math
import os
import statistics
import sys
from collections import Counter

# Candidate file names per result kind; the first one present in a seed dir is used.
RESULT_FILES = {
    "latency": ["latency_results.csv"],
    "abort": ["abort_results.csv", "sunstorm_simulation_abort_rates.csv"],
    "status": ["status_results.csv", "sunstorm_simulation_status.csv"],
}
KEY_COLUMNS = {
    "latency": ["workload", "txn_index"],
    "abort": ["workload", "txn_index", "attempt"],
    "status": ["workload"],
}
STATUS_ALIASES = {
    "ABORT_SATURATED": "THROUGHPUT_UNFULFILLED",
}
KILLED = "SIMULATION_KILLED"
# Tie-break order for the majority vote: the more pessimistic status wins.
STATUS_SEVERITY = [
    "CONVERGED",
    "NOT_CONVERGED",
    "SIMULATION_STOPPED",
    "THROUGHPUT_UNFULFILLED",
]
# What a seed's latency means under each canonical status.
LATENCY_KIND = {
    "CONVERGED": "exact",
    "NOT_CONVERGED": "lower_bound",
    "SIMULATION_STOPPED": "lower_bound",
    "THROUGHPUT_UNFULFILLED": "unbounded",
}
UNKNOWN = "unknown"


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dirs", nargs="+", help="directories searched recursively for results dirs with seed_<s>/ subdirs")
    parser.add_argument("--seeds", required=True, help="comma-separated seeds to aggregate, e.g. --seeds 37,42,73")
    parser.add_argument("--allow-partial", action="store_true",
                        help="aggregate rows missing in some seeds over the seeds that have them (default: skip with a warning)")
    return parser.parse_args()


def find_results_dirs(roots, seeds):
    wanted = [f"seed_{s}" for s in seeds]
    found = []
    for root in roots:
        for dirpath, dirnames, _ in os.walk(root):
            if all(w in dirnames for w in wanted):
                found.append(dirpath)
            # Never descend into seed dirs or earlier aggregates.
            dirnames[:] = [d for d in dirnames if not d.startswith("seed_")]
    return sorted(found)


def read_csv(path):
    with open(path, newline="") as f:
        reader = csv.reader(f)
        header = next(reader)
        rows = [row for row in reader if row]
    return header, rows


def locate(seed_dir, kind):
    for name in RESULT_FILES[kind]:
        if os.path.isfile(os.path.join(seed_dir, name)):
            return name
    return None


def to_float(text):
    try:
        return float(text)
    except ValueError:
        return math.nan


def mean(values):
    return sum(values) / len(values)


def stdev(values):
    if len(values) < 2 or all(v == values[0] for v in values):
        return 0.0
    if any(math.isinf(v) for v in values):
        return math.inf
    return statistics.stdev(values)


def fmt(value):
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    if math.isnan(value):
        return "nan"
    return f"{value:.6g}"


def canonical_status(status):
    return STATUS_ALIASES.get(status, status)


def majority_status(statuses):
    """Killed seeds have no measurement and do not vote, unless every seed was killed."""
    measured = [canonical_status(s) for s in statuses if s != KILLED]
    if not measured:
        return KILLED, Counter({KILLED: len(statuses)})
    counts = Counter(measured)
    top = max(counts.values())
    candidates = [s for s, c in counts.items() if c == top]
    candidates.sort(key=lambda s: STATUS_SEVERITY.index(s) if s in STATUS_SEVERITY else len(STATUS_SEVERITY))
    return candidates[-1], counts


def format_seed_statuses(statuses):
    counts = Counter(statuses)
    return ";".join(f"{s}:{c}" for s, c in sorted(counts.items(), key=lambda sc: (-sc[1], sc[0])))


def seed_latency_kind(status, header, row, where):
    """Classifies one seed's latency row by its status; unknown if the values can't be trusted."""
    kind = LATENCY_KIND.get(status, UNKNOWN)
    if kind == UNKNOWN:
        return kind
    values = {col: to_float(row[i]) for i, col in enumerate(header) if col not in KEY_COLUMNS["latency"]}
    percentiles = [v for col, v in values.items() if col != "avg_latency"]
    if percentiles and all(v == -1 for v in percentiles):
        return UNKNOWN  # no steady-state completions: the simulator writes avg 0, percentiles -1
    if kind == "unbounded":
        consistent = all(math.isinf(v) and v > 0 for v in values.values())
    else:
        consistent = all(math.isfinite(v) for v in values.values())
    if not consistent:
        print(f"warning: {where}: {status} latency row {row} contradicts its status, treated as unknown",
              file=sys.stderr)
        return UNKNOWN
    return kind


def aggregate_kind(results_dir, seeds, kind, allow_partial, status_info):
    """Returns (file name, avg header, avg rows, sd header, sd rows) or None if the file is absent in every seed.

    status_info (filled by the status pass) maps each workload to (majority status, seeds agreeing
    with it, per-seed statuses); numeric aggregation is restricted to those seeds."""
    per_seed = {}
    file_name = None
    for seed in seeds:
        seed_dir = os.path.join(results_dir, f"seed_{seed}")
        name = locate(seed_dir, kind)
        if name is None:
            continue
        file_name = file_name or name
        header, rows = read_csv(os.path.join(seed_dir, name))
        per_seed[seed] = (header, rows)
    if not per_seed:
        return None
    if len(per_seed) < len(seeds):
        missing = [s for s in seeds if s not in per_seed]
        print(f"warning: {results_dir}: no {kind} file for seeds {missing}", file=sys.stderr)
        if not allow_partial:
            return None

    header = next(iter(per_seed.values()))[0]
    key_cols = KEY_COLUMNS[kind]
    key_idx = [header.index(c) for c in key_cols]
    value_idx = [i for i in range(len(header)) if i not in key_idx]

    # Keyed rows per seed; row order follows the first seed that has each key.
    order = []
    by_key = {}
    for seed, (hdr, rows) in per_seed.items():
        if hdr != header:
            print(f"warning: {results_dir}: header mismatch for {kind} in seed_{seed}, skipping", file=sys.stderr)
            return None
        for row in rows:
            key = tuple(row[i] for i in key_idx)
            if key not in by_key:
                by_key[key] = {}
                order.append(key)
            by_key[key][seed] = row

    if kind == "abort":
        fill_missing_attempts(by_key, per_seed, header)

    extra_cols = ["n_used", "seed_statuses"] + (["latency_kind"] if kind == "latency" else [])
    avg_rows, sd_rows, skipped = [], [], 0
    workload_idx = header.index("workload")
    for key in order:
        rows = by_key[key]
        expected = set(per_seed)
        workload = key[key_idx.index(workload_idx)]
        if kind != "status":
            if workload in status_info:
                expected &= status_info[workload][1]
            rows = {s: r for s, r in rows.items() if s in expected}
        if not rows or (len(rows) < len(expected) and not allow_partial):
            skipped += 1
            continue
        key_part = list(key)
        if kind == "status":
            statuses = [rows[s][value_idx[0]] for s in rows]
            winner, counts = majority_status(statuses)
            agreeing = {s for s in rows if canonical_status(rows[s][value_idx[0]]) == winner}
            seed_statuses = format_seed_statuses(statuses)
            status_info[key[0]] = (winner, agreeing, seed_statuses)
            avg_rows.append(key_part + [winner, str(len(agreeing)), seed_statuses])
            sd_rows.append(key_part + [str(len(statuses) - counts[winner])])
            continue

        winner, _, seed_statuses = status_info.get(workload, (None, None, ""))
        if winner is None:
            # No status row for this workload: fall back to plain means over every seed.
            used, value_kind = rows, ""
        elif kind == "latency":
            where = f"{results_dir} {workload} txn {key[1]}"
            seed_kinds = {s: seed_latency_kind(winner, header, r, f"{where} seed_{s}") for s, r in rows.items()}
            used = {s: r for s, r in rows.items() if seed_kinds[s] != UNKNOWN}
            value_kind = LATENCY_KIND.get(winner, UNKNOWN) if used else UNKNOWN
        else:
            used = {} if winner == KILLED else rows
            value_kind = ""
        avg_vals, sd_vals = [], []
        for i in value_idx:
            values = [to_float(r[i]) for r in used.values()]
            avg_vals.append(fmt(mean(values)) if values else "nan")
            sd_vals.append(fmt(stdev(values)) if values else "nan")
        extra = [str(len(used)), seed_statuses] + ([value_kind] if kind == "latency" else [])
        avg_rows.append(key_part + avg_vals + extra)
        sd_rows.append(key_part + sd_vals)
    if skipped:
        print(f"warning: {results_dir}: {kind}: skipped {skipped} rows missing in some seeds", file=sys.stderr)
    return file_name, header + extra_cols, avg_rows, header, sd_rows


def fill_missing_attempts(by_key, per_seed, header):
    """Abort files only list attempts that happened: a missing attempt > 1 row
    means no transaction reached it, i.e. abort probability 0 for that seed."""
    key_cols = KEY_COLUMNS["abort"]
    attempt_pos = key_cols.index("attempt")
    for key, rows in by_key.items():
        if key[attempt_pos] == "1":
            continue
        first_attempt = key[:attempt_pos] + ("1",) + key[attempt_pos + 1:]
        for seed in per_seed:
            if seed not in rows and seed in by_key.get(first_attempt, {}):
                row = [""] * len(header)
                for col, val in zip(key_cols, key):
                    row[header.index(col)] = val
                row[header.index("abort_probability")] = "0"
                rows[seed] = row


def write_csv(path, header, rows):
    with open(path, "w", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(header)
        writer.writerows(rows)


def main():
    args = parse_args()
    seeds = sorted({int(s) for s in args.seeds.split(",") if s})
    results_dirs = find_results_dirs(args.dirs, seeds)
    if not results_dirs:
        print(f"no results directories with seed_{{{','.join(map(str, seeds))}}} found under {args.dirs}", file=sys.stderr)
        return 1
    out_name = "seed_avg_" + "_".join(map(str, seeds))
    for results_dir in results_dirs:
        out_dir = os.path.join(results_dir, out_name)
        os.makedirs(out_dir, exist_ok=True)
        written = []
        status_info = {}
        # Status first: it decides which seeds feed each workload's numeric averages.
        for kind in ("status", "latency", "abort"):
            result = aggregate_kind(results_dir, seeds, kind, args.allow_partial, status_info)
            if result is None:
                continue
            file_name, avg_header, avg_rows, sd_header, sd_rows = result
            stem, ext = os.path.splitext(file_name)
            write_csv(os.path.join(out_dir, f"{stem}_avg{ext}"), avg_header, avg_rows)
            write_csv(os.path.join(out_dir, f"{stem}_sd{ext}"), sd_header, sd_rows)
            written.append(f"{kind}({len(avg_rows)})")
        print(f"{out_dir}: {' '.join(written) or 'nothing written'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

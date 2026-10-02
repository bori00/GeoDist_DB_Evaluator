"""Derives Spanner (2PL) workloads with read-only transactions from the existing MRR set.

Every workload of simulations/2pl/HOT_COLD_Simple_Workload_MRR_WRTT<wrtt>ms is copied unchanged --
database, read-write categories, request rate -- and gains, for each category, a read-only twin:
the same access pattern without writes, at RO_PCT% of the category's rate. The total request rate
grows by RO_PCT% accordingly, so the read-write traffic stays exactly what it was.

RO categories carry zero phase latencies (the simulator times RO transactions itself) and the
workload gains read_time_ms and compute_time_ms, which RO categories require. Each output set also gets a
no_clock_error environment with sawtooth clocks, which the simulator needs for RO transactions.

Usage: python3 generate_2pl_with_ro_workloads.py [--ro-pct 25] [--wrtt 100]
Output: simulations/2pl/HOT_COLD_Simple_Workload_MRR_WithRO_<RO_PCT>pct_WRTT<wrtt>ms
"""

import argparse
import copy
import glob
import json
import os

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", ".."))
SIM_2PL = os.path.join(PROJECT_ROOT, "simulations", "2pl")

PHASE_FIELDS = ("no_locks_1_latency_ms", "read_only_locks_latency_ms",
                "read_write_locks_latency_ms", "min_time_since_t_latest_ms")

# DSQL's no_clock_error: sawtooth uncertainty and error, both zero.
NO_CLOCK_ERROR_ENVIRONMENT = {
    "clock_uncertainty_ms_epsilon": {
        "type": "sawtooth",
        "sync_interim_time_ms": 1000.0,
        "base_epsilon_ms": 0.0,
        "max_epsilon_ms": 0.0,
    },
    "clock_error_ms_epsilon": {
        "type": "sawtooth",
        "sync_interim_time_ms": 1000.0,
        "sync_error_ms": 0.0,
        "min_drift_ms": 0.0,
        "max_drift_ms": 0.0,
        "per_interval_jitter_ms": 0.0,
    },
    "clock_max_offset_ms": 500.0,
}


def read_and_compute_time_ms(wrtt_ms):
    """The disk read and compute times the analytical model used for this WRTT's workloads."""
    config_path = os.path.join(SCRIPT_DIR, f"config_noclockerror_WRTT{wrtt_ms}ms.json")
    with open(config_path, "r", encoding="utf-8") as f:
        environment = json.load(f)["environment"]
    return float(environment["in_region_txn_read_time_ms"]), float(environment["compute_time_ms"])


def read_only_twin(category):
    """@p category without writes, and with the phase latencies the simulator ignores for RO."""
    twin = copy.deepcopy(category)
    for pattern in twin["access_patterns"]:
        if pattern["type"] == "global":
            pattern["num_keys_to_write"] = 0
        else:
            for region in pattern["regions"]:
                region["num_keys_to_write"] = 0
    for field in PHASE_FIELDS:
        twin[field] = 0.0
    return twin


def with_read_only(workload, ro_fraction, read_ms, compute_ms):
    """@p workload plus a read-only twin per category at @p ro_fraction of its rate."""
    out = {}
    for key, value in workload.items():
        out[key] = value
        if key == "allow_wound_after_prepare":
            out["read_time_ms"] = read_ms
            out["compute_time_ms"] = compute_ms
    out.setdefault("read_time_ms", read_ms)
    out.setdefault("compute_time_ms", compute_ms)

    # Weights are fractions of the rate: scaling the rate by (1 + f) and every weight by 1 / (1 + f)
    # keeps each read-write category's absolute rate unchanged.
    scale = 1.0 + ro_fraction
    out["txn_per_second"] = workload["txn_per_second"] * scale
    read_write = copy.deepcopy(workload["categories"])
    read_only = [read_only_twin(c) for c in workload["categories"]]
    for c in read_write:
        c["weight"] = c["weight"] / scale
    for c in read_only:
        c["weight"] = c["weight"] * ro_fraction / scale
    out["categories"] = read_write + read_only
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ro-pct", type=int, default=25, help="RO rate per category, in %% of its rate")
    parser.add_argument("--wrtt", type=int, default=100, help="WRTT of the source set, in ms")
    args = parser.parse_args()

    source_dir = os.path.join(SIM_2PL, f"HOT_COLD_Simple_Workload_MRR_WRTT{args.wrtt}ms")
    output_dir = os.path.join(SIM_2PL, f"HOT_COLD_Simple_Workload_MRR_WithRO_{args.ro_pct}pct_WRTT{args.wrtt}ms")
    sources = sorted(glob.glob(os.path.join(source_dir, "simple_workload_*.json")))
    if not sources:
        raise SystemExit(f"No workloads found in {source_dir}")

    read_ms, compute_ms = read_and_compute_time_ms(args.wrtt)
    os.makedirs(os.path.join(output_dir, "no_clock_error"), exist_ok=True)
    with open(os.path.join(output_dir, "no_clock_error", "environment.json"), "w", encoding="utf-8") as f:
        json.dump(NO_CLOCK_ERROR_ENVIRONMENT, f, indent=2)

    for path in sources:
        with open(path, "r", encoding="utf-8") as f:
            workload = json.load(f)
        # The file name and "name" stay the base workload's, so results line up with the RW-only
        # set; txn_per_second is (1 + RO_PCT/100) times the rate in the name.
        with open(os.path.join(output_dir, os.path.basename(path)), "w", encoding="utf-8") as f:
            json.dump(with_read_only(workload, args.ro_pct / 100.0, read_ms, compute_ms), f, indent=2)

    print(f"Wrote {len(sources)} workloads and no_clock_error/environment.json to {output_dir}")


if __name__ == "__main__":
    main()

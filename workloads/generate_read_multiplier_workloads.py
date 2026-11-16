"""Derives Read<N>X variants of the HOT_COLD_Simple_Workload simulator sets: every category reads N
times as many keys, from every table and region, and is otherwise unchanged. Writes, rates, phase
latencies and the other fields are copied as they are; the analytical phase latencies do not depend
on how many keys a transaction reads.

Each set's clock environments (<subfolder>/environment.json) are copied along, without results.

Usage: python3 generate_read_multiplier_workloads.py --read-multiplier N [--wrtt 100] [--only SET]
Output: simulations/<sim>/<set>_Read<N>X_WRTT<wrtt>ms, for every set in SOURCE_SETS.
"""

import argparse
import copy
import glob
import json
import os
import shutil

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (simulator, set name without _WRTT<value>ms)
SOURCE_SETS = [
    ("2pl", "HOT_COLD_Simple_Workload_MRR"),
    ("2pl", "HOT_COLD_Simple_Workload_SRR"),
    ("2pl", "HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"),
    ("2pl", "HOT_COLD_Simple_Workload_MRR_SingleShardPerRegion"),
    ("cockroach", "HOT_COLD_SIMPLE_WORKLOAD_MRR"),
    ("cockroach", "HOT_COLD_SIMPLE_WORKLOAD_SRR"),
    ("dsql", "HOT_COLD_SIMPLE_WORKLOAD_MRR"),
    ("dsql", "HOT_COLD_SIMPLE_WORKLOAD_MRR_SELECT_FOR_KEY_SHARE"),
    ("dsql", "HOT_COLD_SIMPLE_WORKLOAD_MRR_SELECT_FOR_UPDATE"),
    ("ssi", "HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt"),
    ("ssi", "HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts"),
    ("sunstorm", "HOT_COLD_SIMPLE_WORKLOAD_SRR"),
]


def keys_per_region(workload):
    return {t["name"]: t["num_keys_per_region"] for t in workload["tables"]}


def with_read_multiplier(workload, n):
    """@p workload with every num_keys_to_read multiplied by @p n.
    @throws ValueError if a category would read more distinct keys than its table has, which would
            make the key generator loop forever."""
    out = copy.deepcopy(workload)
    per_region = keys_per_region(workload)
    num_regions = workload["num_regions"]

    def scale(entry, available, where):
        entry["num_keys_to_read"] *= n
        if entry["num_keys_to_read"] > available:
            raise ValueError(f"{workload['name']}: {entry['num_keys_to_read']} reads from {where}, "
                             f"which has only {available} keys")

    for category in out["categories"]:
        for pattern in category["access_patterns"]:
            table = pattern["table_name"]
            if pattern["type"] == "global":
                scale(pattern, per_region[table] * num_regions, f"table {table}")
            elif "regions" in pattern:
                for region in pattern["regions"]:
                    scale(region, per_region[table], f"table {table} in one region")
            else:  # Cockroach: {"region_access_patterns": {"<region>": {...}}}
                for region in pattern["region_access_patterns"].values():
                    scale(region, per_region[table], f"table {table} in one region")
    return out


def generate(simulator, base, n, wrtt):
    sim_dir = os.path.join(PROJECT_ROOT, "simulations", simulator)
    source_dir = os.path.join(sim_dir, f"{base}_WRTT{wrtt}ms")
    output_dir = os.path.join(sim_dir, f"{base}_Read{n}X_WRTT{wrtt}ms")
    sources = sorted(glob.glob(os.path.join(source_dir, "simple_workload_*.json")))
    if not sources:
        raise SystemExit(f"No workloads found in {source_dir}")

    os.makedirs(output_dir, exist_ok=True)
    for env in sorted(glob.glob(os.path.join(source_dir, "*", "environment.json"))):
        subfolder = os.path.basename(os.path.dirname(env))
        os.makedirs(os.path.join(output_dir, subfolder), exist_ok=True)
        shutil.copyfile(env, os.path.join(output_dir, subfolder, "environment.json"))

    for path in sources:
        with open(path, "r", encoding="utf-8") as f:
            workload = json.load(f)
        # File name and "name" stay the base workload's, so results line up with the base set.
        with open(os.path.join(output_dir, os.path.basename(path)), "w", encoding="utf-8") as f:
            json.dump(with_read_multiplier(workload, n), f, indent=2)
    print(f"Wrote {len(sources)} workloads to {output_dir}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--read-multiplier", type=int, required=True, help="N: keys read per txn, times")
    parser.add_argument("--wrtt", type=int, default=100, help="WRTT of the source sets, in ms")
    parser.add_argument("--only", help="only the source sets named exactly SET, e.g. "
                                       "HOT_COLD_SIMPLE_WORKLOAD_MRR_SELECT_FOR_UPDATE")
    args = parser.parse_args()
    if args.read_multiplier < 1:
        raise SystemExit("--read-multiplier must be at least 1")
    sets = [(sim, base) for sim, base in SOURCE_SETS if args.only in (None, base)]
    if not sets:
        raise SystemExit(f"--only {args.only} matches no source set")
    for simulator, base in sets:
        generate(simulator, base, args.read_multiplier, args.wrtt)


if __name__ == "__main__":
    main()

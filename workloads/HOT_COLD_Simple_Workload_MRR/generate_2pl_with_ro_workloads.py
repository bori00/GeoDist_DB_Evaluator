"""Derives Spanner (2PL), MRR workloads with read-only transactions from the existing set; see
workloads/ro_workloads.py for how.

With --single-shard-per-region, the source is the _SingleShardPerRegion set, whose flag is copied
along.

Usage: python3 generate_2pl_with_ro_workloads.py [--ro-pct 25] [--wrtt 100] [--single-shard-per-region]
Output: simulations/2pl/HOT_COLD_Simple_Workload_MRR[_SingleShardPerRegion]_WithRO_<RO_PCT>pct_WRTT<wrtt>ms
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import ro_workloads


def main():
    args = ro_workloads.parse_args(__doc__, extra=[
        ("--single-shard-per-region", {"action": "store_true",
                                       "help": "derive from the _SingleShardPerRegion set"}),
    ])
    base = "HOT_COLD_Simple_Workload_MRR" + ("_SingleShardPerRegion" if args.single_shard_per_region else "")
    ro_workloads.generate_spanner(os.path.dirname(os.path.abspath(__file__)), base, args.ro_pct, args.wrtt)


if __name__ == "__main__":
    main()

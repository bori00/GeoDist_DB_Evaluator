"""Derives SSI SRR workloads with read-only transactions from the existing set; see
workloads/ro_workloads.py for how.

Usage: python3 generate_ssi_with_ro_workloads.py [--ro-pct 25] [--wrtt 100] [--max-attempts 1]
Output: simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_<attempts>_WithRO_<RO_PCT>pct_WRTT<wrtt>ms,
from the _1_attempt or _<n>_attempts set.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import ro_workloads


def main():
    args = ro_workloads.parse_args(__doc__, extra=[
        ("--max-attempts", dict(type=int, default=1, help="max_attempts_in_db of the source set"))])
    attempts_name = "1_attempt" if args.max_attempts == 1 else f"{args.max_attempts}_attempts"
    ro_workloads.generate_without_phases("ssi", f"HOT_COLD_SIMPLE_WORKLOAD_SRR_{attempts_name}",
                                         args.ro_pct, args.wrtt)


if __name__ == "__main__":
    main()

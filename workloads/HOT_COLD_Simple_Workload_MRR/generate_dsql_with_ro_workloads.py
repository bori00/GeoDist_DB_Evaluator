"""Derives DSQL, MRR workloads with read-only transactions from the existing set; see
workloads/ro_workloads.py for how.

Usage: python3 generate_dsql_with_ro_workloads.py [--ro-pct 25] [--wrtt 100]
Output: simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR_WithRO_<RO_PCT>pct_WRTT<wrtt>ms
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import ro_workloads


def main():
    args = ro_workloads.parse_args(__doc__)
    ro_workloads.generate_dsql("HOT_COLD_SIMPLE_WORKLOAD_MRR", args.ro_pct, args.wrtt)


if __name__ == "__main__":
    main()

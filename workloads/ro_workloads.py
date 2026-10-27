"""Shared logic of the generators that add read-only (RO) transactions to an existing workload set.

Every workload of a source set (simulations/<sim>/<base>_WRTT<wrtt>ms) is copied unchanged --
database, read-write categories, request rate -- and gains, for each category, a read-only twin:
the same access pattern without writes, at RO_PCT% of the category's rate. The total request rate
grows by RO_PCT% accordingly, so the read-write traffic stays exactly what it was, and so does the
rate in the file name. Twins come after the read-write categories, in the same order.

With separate_stream (the default), the read-only traffic is instead its own stream: txn_per_second and
the read-write weights stay exactly as in the source, the twins keep their source weights, now
relative to the read-only stream, and ro_txn_per_second gives that stream's rate. The simulator then
generates exactly the read-write transactions of the source workload.

What else an RO twin needs differs per simulator (phase latencies, extra root fields, a clock
environment), so each generator passes that in. Output: simulations/<sim>/<base>_WithRO_<RO_PCT>pct_WRTT<wrtt>ms.
"""

import argparse
import copy
import glob
import json
import os

WORKLOADS_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.dirname(WORKLOADS_DIR)

# DSQL's no_clock_error: sawtooth uncertainty and error, both zero. Spanner needs sawtooth clocks
# for RO transactions, and its own sets only have distribution-based ones.
ZERO_SAWTOOTH_ENVIRONMENT = {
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


def parse_args(description, extra=()):
    """--ro-pct and --wrtt, plus @p extra as (flag, add_argument kwargs) pairs."""
    parser = argparse.ArgumentParser(description=description,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ro-pct", type=int, default=25, help="RO rate per category, in %% of its rate")
    parser.add_argument("--wrtt", type=int, default=100, help="WRTT of the source set, in ms")
    for flag, kwargs in extra:
        parser.add_argument(flag, **kwargs)
    return parser.parse_args()


def read_and_compute_time_ms(config_path):
    """The disk read and compute times in an analytical config's environment."""
    with open(config_path, "r", encoding="utf-8") as f:
        environment = json.load(f)["environment"]
    return float(environment["in_region_txn_read_time_ms"]), float(environment["compute_time_ms"])


def without_writes(category):
    """A copy of @p category whose access patterns write nothing."""
    twin = copy.deepcopy(category)
    for pattern in twin["access_patterns"]:
        if pattern["type"] == "global":
            pattern["num_keys_to_write"] = 0
        elif "regions" in pattern:
            for region in pattern["regions"]:
                region["num_keys_to_write"] = 0
        else:  # Cockroach: {"region_access_patterns": {"<region>": {...}}}
            for region in pattern["region_access_patterns"].values():
                region["num_keys_to_write"] = 0
    return twin


def with_read_only(workload, ro_fraction, make_twin, root_fields=None, root_fields_after=None,
                   separate_stream=True):
    """@p workload plus a read-only twin per category at @p ro_fraction of its rate.

    @param make_twin Turns a category into its RO twin (writes removed, plus whatever else the
           simulator needs).
    @param root_fields Extra root fields, inserted after the key @p root_fields_after if present,
           else at the end.
    """
    root_fields = root_fields or {}
    out = {}
    for key, value in workload.items():
        out[key] = value
        if separate_stream and key == "txn_per_second":
            out["ro_txn_per_second"] = workload["txn_per_second"] * ro_fraction
        if key == root_fields_after:
            out.update(root_fields)
    for key, value in root_fields.items():
        out.setdefault(key, value)

    if separate_stream:
        out["categories"] = copy.deepcopy(workload["categories"]) + [make_twin(c) for c in workload["categories"]]
        return out

    # Weights are fractions of the rate: scaling the rate by (1 + f) and every weight by 1 / (1 + f)
    # keeps each read-write category's absolute rate unchanged.
    scale = 1.0 + ro_fraction
    out["txn_per_second"] = workload["txn_per_second"] * scale
    read_write = copy.deepcopy(workload["categories"])
    read_only = [make_twin(c) for c in workload["categories"]]
    for c in read_write:
        c["weight"] = c["weight"] / scale
    for c in read_only:
        c["weight"] = c["weight"] * ro_fraction / scale
    out["categories"] = read_write + read_only
    return out


def generate(simulator, base, ro_pct, wrtt, make_twin, root_fields=None, root_fields_after=None,
             environments=None, separate_stream=True, variant=""):
    """Writes simulations/<simulator>/<base>_WithRO<variant>_<ro_pct>pct_WRTT<wrtt>ms.

    @param environments {subfolder: environment JSON}, each written to <subfolder>/environment.json
           of the output set.
    @param variant Glued to "WithRO" in the output name, e.g. "_SRRRo".
    """
    sim_dir = os.path.join(PROJECT_ROOT, "simulations", simulator)
    source_dir = os.path.join(sim_dir, f"{base}_WRTT{wrtt}ms")
    output_dir = os.path.join(sim_dir, f"{base}_WithRO{variant}_{ro_pct}pct_WRTT{wrtt}ms")
    sources = sorted(glob.glob(os.path.join(source_dir, "simple_workload_*.json")))
    if not sources:
        raise SystemExit(f"No workloads found in {source_dir}")

    os.makedirs(output_dir, exist_ok=True)
    for subfolder, environment in (environments or {}).items():
        os.makedirs(os.path.join(output_dir, subfolder), exist_ok=True)
        with open(os.path.join(output_dir, subfolder, "environment.json"), "w", encoding="utf-8") as f:
            json.dump(environment, f, indent=2)

    for path in sources:
        with open(path, "r", encoding="utf-8") as f:
            workload = json.load(f)
        # The file name and "name" stay the base workload's, so results line up with the RW-only
        # set; the total rate is (1 + ro_pct/100) times the rate in the name.
        out = with_read_only(workload, ro_pct / 100.0, make_twin, root_fields, root_fields_after,
                             separate_stream)
        with open(os.path.join(output_dir, os.path.basename(path)), "w", encoding="utf-8") as f:
            json.dump(out, f, indent=2)

    print(f"Wrote {len(sources)} workloads to {output_dir}")


def source_environment(simulator, base, wrtt, subfolder):
    """The environment.json of @p subfolder in the source set, to reuse it unchanged."""
    path = os.path.join(PROJECT_ROOT, "simulations", simulator, f"{base}_WRTT{wrtt}ms", subfolder,
                        "environment.json")
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


# --- Per simulator: what an RO twin carries besides the dropped writes ---------------------------

def generate_spanner(set_dir, base, ro_pct, wrtt):
    """Spanner (2PL): RO categories carry zero phase latencies, since the simulator times RO
    transactions itself, and the workload gains read_time_ms and compute_time_ms, which RO
    categories require, from the config the source set's phase latencies came from. The
    no_clock_error environment has sawtooth clocks, which RO needs."""
    read_ms, compute_ms = read_and_compute_time_ms(
        os.path.join(set_dir, f"phase_latencies_WRTT{wrtt}ms", "config_for_phase_latencies_spanner.json"))

    def twin(category):
        out = without_writes(category)
        for field in ("no_locks_1_latency_ms", "read_only_locks_latency_ms",
                      "read_write_locks_latency_ms", "min_time_since_t_latest_ms"):
            out[field] = 0.0
        return out

    generate("2pl", base, ro_pct, wrtt, twin,
             root_fields={"read_time_ms": read_ms, "compute_time_ms": compute_ms},
             root_fields_after="allow_wound_after_prepare",
             environments={"no_clock_error": ZERO_SAWTOOTH_ENVIRONMENT})


def generate_cockroach(base, ro_pct, wrtt):
    """CockroachDB: RO uses only no_contention_phase_1; the simulator adds the read, the trip back
    and the compute itself, so the later phases are 0."""
    def twin(category):
        out = without_writes(category)
        for field in ("read_timestamp_marked", "write_intent_stored", "no_contention_phase_2"):
            out[field] = 0.0
        return out

    generate("cockroach", base, ro_pct, wrtt, twin,
             environments={"no_clock_error": source_environment("cockroach", base, wrtt, "no_clock_error")})


def generate_dsql(base, ro_pct, wrtt):
    """DSQL: RO executes for pre_commit_decide_latency_ms (reads and compute, as for its RW
    counterpart) and is done, with no validation, so the post-decision latencies are 0."""
    def twin(category):
        out = without_writes(category)
        out["post_commit_latency_ms"] = 0.0
        out["post_abort_latency_ms"] = 0.0
        return out

    generate("dsql", base, ro_pct, wrtt, twin,
             environments={"no_clock_error": source_environment("dsql", base, wrtt, "no_clock_error")})


def generate_without_phases(simulator, base, ro_pct, wrtt, root_fields=None, root_fields_after=None,
                            variant=""):
    """SSI and Sunstorm: categories carry no latencies, the simulator derives RO timing from the
    access pattern, so a twin only drops the writes."""
    generate(simulator, base, ro_pct, wrtt, without_writes, root_fields, root_fields_after,
             variant=variant)

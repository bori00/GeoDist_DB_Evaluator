import os
import json
import csv
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import translator_input

# Flag -> (select_mode, output set suffix).
SELECT_MODE_FLAGS = {
    "--select-for-key-share": ("FOR_KEY_SHARE", "_SELECT_FOR_KEY_SHARE"),
    "--select-for-update": ("FOR_UPDATE", "_SELECT_FOR_UPDATE"),
}
# Takes a value: the workloads' "crossbar_delay_ms".
CROSSBAR_FLAG = "--crossbar-delay-ms"

def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.abspath(os.path.join(script_dir, "..", ".."))

    # Every read becomes SELECT ... FOR KEY SHARE / FOR UPDATE, written to its own set; a Crossbar
    # delay (PR_dsql_crossbar_delay.md) likewise gets its own set, suffixed _CROSSBAR<ms>ms.
    extra_args = sys.argv[2:]
    options = " or ".join(SELECT_MODE_FLAGS)
    crossbar_delay_ms = None
    if CROSSBAR_FLAG in extra_args:
        at = extra_args.index(CROSSBAR_FLAG)
        if at + 1 >= len(extra_args):
            print(f"Error: {CROSSBAR_FLAG} takes a value in milliseconds.")
            sys.exit(1)
        crossbar_delay_ms = float(extra_args[at + 1])
        if crossbar_delay_ms < 0:
            print(f"Error: {CROSSBAR_FLAG} must not be negative.")
            sys.exit(1)
        del extra_args[at:at + 2]
    for arg in extra_args:
        if arg not in SELECT_MODE_FLAGS:
            print(f"Error: unknown option '{arg}'. The only options are {options} and {CROSSBAR_FLAG} <ms>.")
            sys.exit(1)
    if len(extra_args) > 1:
        print(f"Error: pass at most one of {options}.")
        sys.exit(1)
    select_mode, output_suffix = SELECT_MODE_FLAGS[extra_args[0]] if extra_args else (None, "")
    if crossbar_delay_ms is not None:
        output_suffix += f"_CROSSBAR{crossbar_delay_ms:g}ms"
    output_name = "HOT_COLD_SIMPLE_WORKLOAD_MRR" + output_suffix

    csv_filepath, wrtt_ms, output_dir = translator_input.resolve_from_phase_latencies(
        sys.argv,
        csv_basename="DSQL_latency_phases_results.csv",
        output_parent=os.path.join(project_root, "simulations", "dsql"),
        output_name=output_name,
        usage_hint="HOT_COLD_Simple_Workload_MRR/phase_latencies_WRTT50ms",
        extra_usage=f" [{' | '.join(SELECT_MODE_FLAGS)}] [{CROSSBAR_FLAG} <ms>]")

    
    # Read phase latencies mapping: (workload_name, txn_index) -> (pre_commit_decide_ms, post_commit_ms, post_abort_ms)
    phase_latencies = {}
    print(f"Reading phase latencies from: {csv_filepath}")
    with open(csv_filepath, "r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for row in reader:
            wl_name = row["workload"]
            txn_idx = int(row["txn_index"])
            p0 = float(row["success_latency_phase_0"])
            p1 = float(row["success_latency_phase_1"])
            p2 = float(row["success_latency_phase_2"])
            phase_latencies[(wl_name, txn_idx)] = (p0, p1, p2)

    os.makedirs(output_dir, exist_ok=True)

    # Process all analytical workload JSON files in script_dir
    workload_files = [f for f in os.listdir(script_dir) if f.startswith("simple_workload_") and f.endswith(".json")]
    workload_files.sort()

    print(f"Converting {len(workload_files)} analytical workloads into DSQL simulator workloads in: {output_dir}")

    for w_file in workload_files:
        w_path = os.path.join(script_dir, w_file)
        with open(w_path, "r", encoding="utf-8") as f:
            analytical_wl = json.load(f)

        wl_name = analytical_wl["name"]
        tps = analytical_wl["txn_per_second"]
        db_size = analytical_wl["db_size"]
        num_regions = db_size["region_count"]

        # Tables definition
        tables = []
        for t_name, t_info in db_size["tables"].items():
            tables.append({
                "name": t_name,
                "num_keys_per_region": t_info["keys_per_region_count"]
            })

        categories = []
        for txn_idx, txn_data in enumerate(analytical_wl["txn_types"]):
            txn_name = txn_data["name"]
            proportion = float(txn_data["proportion"])

            # Retrieve phase latencies (pre_commit_decide_ms, post_commit_ms, post_abort_ms)
            p0, p1, p2 = phase_latencies.get((wl_name, txn_idx), (0.0, 0.0, 0.0))

            if txn_name == "SR-Txn":
                # Represent SR txns by separate types, each accessing data in its own region only
                weight_per_region = proportion / float(num_regions)
                for r in range(num_regions):
                    cat = {
                        "weight": weight_per_region,
                        "pre_commit_decide_latency_ms": p0,
                        "post_commit_latency_ms": p1,
                        "post_abort_latency_ms": p2,
                        "access_patterns": [
                            {
                                "type": "regional",
                                "table_name": "Hot",
                                "regions": [
                                    {
                                        "region_id": r,
                                        "num_keys_to_read": 1,
                                        "num_keys_to_write": 1
                                    }
                                ]
                            },
                            {
                                "type": "regional",
                                "table_name": "Cold",
                                "regions": [
                                    {
                                        "region_id": r,
                                        "num_keys_to_read": 1,
                                        "num_keys_to_write": 1
                                    }
                                ]
                            }
                        ]
                    }
                    categories.append(cat)
            elif txn_name == "MR-Txn":
                # MR txns access data globally across regions (3 keys read/write per table)
                cat = {
                    "weight": proportion,
                    "pre_commit_decide_latency_ms": p0,
                    "post_commit_latency_ms": p1,
                    "post_abort_latency_ms": p2,
                    "access_patterns": [
                        {
                            "type": "global",
                            "table_name": "Hot",
                            "num_keys_to_read": 3,
                            "num_keys_to_write": 3
                        },
                        {
                            "type": "global",
                            "table_name": "Cold",
                            "num_keys_to_read": 3,
                            "num_keys_to_write": 3
                        }
                    ]
                }
                categories.append(cat)
            else:
                cat = {
                    "weight": proportion,
                    "pre_commit_decide_latency_ms": p0,
                    "post_commit_latency_ms": p1,
                    "post_abort_latency_ms": p2,
                    "access_patterns": [
                        {
                            "type": "global",
                            "table_name": "Hot",
                            "num_keys_to_read": 1,
                            "num_keys_to_write": 1
                        }
                    ]
                }
                categories.append(cat)

        dsql_workload = {
            "name": wl_name,
            "min_simulation_duration_ms": 10000.0,
            "txn_per_second": float(tps),
            "num_regions": num_regions,
            "restart_aborted_txns": True,
            "kWRTTMs": float(wrtt_ms),
            "tables": tables,
            "categories": categories
        }
        # Only when set, so the default sets stay byte-identical.
        if select_mode:
            dsql_workload["select_mode"] = select_mode
        if crossbar_delay_ms is not None:
            dsql_workload["crossbar_delay_ms"] = crossbar_delay_ms

        out_path = os.path.join(output_dir, w_file)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(dsql_workload, f, indent=2)

    print("All DSQL simulation workloads generated successfully!")

if __name__ == "__main__":
    main()

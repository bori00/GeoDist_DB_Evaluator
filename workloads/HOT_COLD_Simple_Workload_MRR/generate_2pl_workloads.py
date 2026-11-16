import os
import json
import csv
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import translator_input

SINGLE_SHARD_FLAG = "--single-shard-per-region"


def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.abspath(os.path.join(script_dir, "..", ".."))
    
    # --single-shard-per-region: sets the simulator flag of that name (MRR only), which shortens
    # the final stage of single-region txns by 1 WRTT, and writes a set of its own.
    extra_args = sys.argv[2:]
    unknown = [arg for arg in extra_args if arg != SINGLE_SHARD_FLAG]
    if unknown:
        print(f"Error: unknown argument(s): {' '.join(unknown)}")
        exit(1)
    single_shard_per_region = SINGLE_SHARD_FLAG in extra_args

    csv_filepath, wrtt_ms, output_dir = translator_input.resolve_from_phase_latencies(
        sys.argv,
        csv_basename="spanner_latency_phases_results.csv",
        output_parent=os.path.join(project_root, "simulations", "2pl"),
        output_name="HOT_COLD_Simple_Workload_MRR" + ("_SingleShardPerRegion" if single_shard_per_region else ""),
        usage_hint="HOT_COLD_Simple_Workload_MRR/phase_latencies_WRTT50ms",
        extra_usage=f" [{SINGLE_SHARD_FLAG}]")

    
    # Read phase latencies mapping: (workload_name, txn_index) -> (phase_0, phase_1, phase_2)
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
            # SpannerNetworkingOnly reports min_time_since_t_latest as the phase after the
            # networking ones. Required: the 2PL simulator needs it to size the commit wait,
            # and a stale CSV without it must fail loudly rather than default to zero.
            if "success_latency_phase_4" not in row:
                print(f"Error: {csv_filepath} has no 'success_latency_phase_4' column. "
                      "Regenerate it with latency_phases_main before running this script.")
                exit(1)
            min_t = float(row["success_latency_phase_4"])
            phase_latencies[(wl_name, txn_idx)] = (p0, p1, p2, min_t)

    os.makedirs(output_dir, exist_ok=True)

    # Process all analytical workload JSON files in script_dir
    workload_files = [f for f in os.listdir(script_dir) if f.startswith("simple_workload_") and f.endswith(".json")]
    workload_files.sort()

    print(f"Converting {len(workload_files)} analytical workloads into 2PL simulator workloads in: {output_dir}")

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

            # Retrieve phase latencies (phase 0, phase 1, phase 2)
            p0, p1, p2, min_t = phase_latencies.get((wl_name, txn_idx), (0.0, 0.0, 0.0, 0.0))

            if txn_name == "SR-Txn":
                # Represent SR txns by 3 separate types, each accessing data in its own region only
                weight_per_region = proportion / float(num_regions)
                for r in range(num_regions):
                    cat = {
                        "weight": weight_per_region,
                        "no_locks_1_latency_ms": p0,
                        "read_only_locks_latency_ms": p1,
                        "read_write_locks_latency_ms": p2,
                        "min_time_since_t_latest_ms": min_t,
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
                    "no_locks_1_latency_ms": p0,
                    "read_only_locks_latency_ms": p1,
                    "read_write_locks_latency_ms": p2,
                    "min_time_since_t_latest_ms": min_t,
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
                    "no_locks_1_latency_ms": p0,
                    "read_only_locks_latency_ms": p1,
                    "read_write_locks_latency_ms": p2,
                    "min_time_since_t_latest_ms": min_t,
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

        pl2_workload = {
            "name": wl_name,
            "min_simulation_duration_ms": 10000.0,
            "txn_per_second": float(tps),
            "wrtt_ms": wrtt_ms,
            "num_regions": num_regions,
            "restart_aborted_txns": True,
            "allow_wound_after_prepare": False,
            "replication": "MRR",
            "single_shard_per_region": single_shard_per_region,
            "tables": tables,
            "categories": categories
        }

        out_path = os.path.join(output_dir, w_file)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(pl2_workload, f, indent=2)

    print("All 2PL simulation workloads generated successfully!")

if __name__ == "__main__":
    main()

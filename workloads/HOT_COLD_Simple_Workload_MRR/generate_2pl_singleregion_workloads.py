import os
import json
import csv
import sys

def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.abspath(os.path.join(script_dir, "..", ".."))
    
    # Input CSV filepath can be passed as command line argument or searched in default locations
    if len(sys.argv) > 1:
        csv_filepath = os.path.abspath(sys.argv[1])
    else:
        csv_filepath = os.path.join(script_dir, "singleregionspanner_latency_phases_results.csv")
        if not os.path.exists(csv_filepath):
            csv_filepath = os.path.join(project_root, "singleregionspanner_latency_phases_results.csv")
    
    # Read phase latencies mapping: (workload_name, txn_index) -> (phase_0, phase_1, phase_2)
    phase_latencies = {}
    if os.path.exists(csv_filepath):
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
    else:
        exit(1)

    # ASSUMPTION: the SingleRegionSpanner analytical model does not model clock uncertainty at
    # all, so its phase export carries no min_time_since_t_latest phase to copy. A single-region
    # deployment commits locally, with nothing necessarily elapsed since t_latest was taken, so
    # zero is the faithful value: any commit wait the simulator applies is then the full
    # 2*epsilon. With an all-zero epsilon environment this makes no difference; it only matters
    # once this set is evaluated under a non-zero clock uncertainty.
    MIN_TIME_SINCE_T_LATEST_MS = 0.0

    # Output directory for 2PL simulation workloads
    output_dir = os.path.join(project_root, "simulations", "2pl", "HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner")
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
            p0, p1, p2 = phase_latencies.get((wl_name, txn_idx), (0.0, 0.0, 0.0))

            if txn_name == "SR-Txn":
                # Represent SR txns by 3 separate types, each accessing data in its own region only
                weight_per_region = proportion / float(num_regions)
                for r in range(num_regions):
                    cat = {
                        "weight": weight_per_region,
                        "no_locks_1_latency_ms": p0,
                        "read_only_locks_latency_ms": p1,
                        "read_write_locks_latency_ms": p2,
                        "min_time_since_t_latest_ms": MIN_TIME_SINCE_T_LATEST_MS,
                        "sent_remotely_pct": (float(num_regions) - 1) / float(num_regions),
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
                    "min_time_since_t_latest_ms": MIN_TIME_SINCE_T_LATEST_MS,
                    "sent_remotely_pct":  (float(num_regions) - 1) / float(num_regions),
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
                    "min_time_since_t_latest_ms": MIN_TIME_SINCE_T_LATEST_MS,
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
            "wrtt_ms": 100,
            "num_regions": num_regions,
            "restart_aborted_txns": True,
            "tables": tables,
            "categories": categories
        }

        out_path = os.path.join(output_dir, w_file)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(pl2_workload, f, indent=2)

    print("All 2PL simulation workloads generated successfully!")

if __name__ == "__main__":
    main()

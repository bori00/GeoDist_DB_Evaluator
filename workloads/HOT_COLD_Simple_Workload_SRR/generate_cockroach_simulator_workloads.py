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
        csv_filepath = os.path.join(script_dir, "cockroach_latency_phases_results.csv")
        if not os.path.exists(csv_filepath):
            csv_filepath = os.path.join(project_root, "workloads", "HOT_COLD_Simple_Workload_SRR", "cockroach_latency_phases_results.csv")
    
    # Read phase latencies mapping: (workload_name, txn_index) -> (p0, p1, p2, p3)
    phase_latencies = {}
    if os.path.exists(csv_filepath):
        print(f"Reading CockroachDB phase latencies from: {csv_filepath}")
        with open(csv_filepath, "r", encoding="utf-8") as f:
            reader = csv.DictReader(f)
            for row in reader:
                wl_name = row["workload"]
                txn_idx = int(row["txn_index"])
                p0 = float(row.get("success_latency_phase_0", 0.0))
                p1 = float(row.get("success_latency_phase_1", 0.0))
                p2 = float(row.get("success_latency_phase_2", 0.0))
                p3 = float(row.get("success_latency_phase_3", 0.0))
                phase_latencies[(wl_name, txn_idx)] = (p0, p1, p2, p3)
    else:
        print(f"Warning: Phase latencies CSV file '{csv_filepath}' not found. Using default phase latencies (0.0, 0.0, 0.0, 0.0).")

    # Output directory for CockroachDB simulation workloads
    output_dir = os.path.join(project_root, "cockroach_simulation", "HOT_COLD_SIMPLE_WORKLOAD_SRR", "no_clock_error")
    os.makedirs(output_dir, exist_ok=True)

    # Process all analytical workload JSON files in script_dir
    workload_files = [f for f in os.listdir(script_dir) if f.startswith("simple_workload_") and f.endswith(".json")]
    workload_files.sort()

    print(f"Converting {len(workload_files)} analytical workloads into CockroachDB simulator workloads in: {output_dir}")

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

            # Retrieve CockroachDB phase latencies (phase 0, phase 1, phase 2, phase 3)
            p0, p1, p2, p3 = phase_latencies.get((wl_name, txn_idx), (0.0, 0.0, 0.0, 0.0))

            if txn_name == "SR-Txn":
                # Represent SR txns by 3 separate types, each accessing data in its own home region only
                weight_per_region = proportion / float(num_regions)
                for r in range(num_regions):
                    cat = {
                        "weight": weight_per_region,
                        "no_contention_phase_1": p0,
                        "read_timestamp_marked": p1,
                        "write_intent_stored": p2,
                        "no_contention_phase_2": p3,
                        "home_region_id": r,
                        "is_random_home_region": False,
                        "access_patterns": [
                            {
                                "type": "regional",
                                "table_name": "Hot",
                                "region_access_patterns": {
                                    str(r): {
                                        "num_keys_to_read": 1,
                                        "num_keys_to_write": 1
                                    }
                                }
                            },
                            {
                                "type": "regional",
                                "table_name": "Cold",
                                "region_access_patterns": {
                                    str(r): {
                                        "num_keys_to_read": 1,
                                        "num_keys_to_write": 1
                                    }
                                }
                            }
                        ]
                    }
                    categories.append(cat)
            elif txn_name == "MR-Txn":
                # MR txns access data globally across regions (3 keys read/write per table)
                cat = {
                    "weight": proportion,
                    "no_contention_phase_1": p0,
                    "read_timestamp_marked": p1,
                    "write_intent_stored": p2,
                    "no_contention_phase_2": p3,
                    "home_region_id": 0,
                    "is_random_home_region": True,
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
                    "no_contention_phase_1": p0,
                    "read_timestamp_marked": p1,
                    "write_intent_stored": p2,
                    "no_contention_phase_2": p3,
                    "home_region_id": 0,
                    "is_random_home_region": True,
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

        cockroach_workload = {
            "name": wl_name,
            "min_simulation_duration_ms": 10000.0,
            "txn_per_second": float(tps),
            "num_regions": num_regions,
            "restart_aborted_txns": True,
            "wrtt_ms": 100.0,
            "max_clock_offset_ms": 500.0,
            "in_region_read_time_ms": 6.0,
            "in_region_write_time_ms": 6.0,
            "in_region_compute_time_ms": 6.0,
            "tables": tables,
            "categories": categories
        }

        out_path = os.path.join(output_dir, w_file)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(cockroach_workload, f, indent=2)

    print("All CockroachDB simulation workloads generated successfully!")

if __name__ == "__main__":
    main()

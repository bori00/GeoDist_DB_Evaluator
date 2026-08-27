import os
import json
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import translator_input

def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.abspath(os.path.join(script_dir, "..", ".."))
    
    # How many times a transaction may be retried inside the database before the client sees the
    # abort. It changes the workload rather than the model, so it belongs in the set's name -- the
    # existing sets are _1_attempt and _3_attempts, and that spelling is kept.
    max_attempts = 1
    if len(sys.argv) > 2:
        try:
            max_attempts = int(sys.argv[2])
        except ValueError:
            print(f"Error: max_attempts must be a whole number, got '{sys.argv[2]}'.")
            sys.exit(1)
        if max_attempts < 1:
            print(f"Error: max_attempts must be at least 1, got {max_attempts}.")
            sys.exit(1)

    attempts_name = "1_attempt" if max_attempts == 1 else f"{max_attempts}_attempts"
    wrtt_ms, output_dir = translator_input.resolve_from_wrtt(
        sys.argv,
        output_parent=os.path.join(project_root, "simulations", "ssi"),
        output_name=f"HOT_COLD_SIMPLE_WORKLOAD_SRR_{attempts_name}",
        usage_hint="generate_ssi_simulator_workloads.py 50 3",
        extra_usage=" [max_attempts]")
    os.makedirs(output_dir, exist_ok=True)

    # Process all analytical workload JSON files in script_dir
    workload_files = [f for f in os.listdir(script_dir) if f.startswith("simple_workload_") and f.endswith(".json")]
    workload_files.sort()

    print(f"Converting {len(workload_files)} SRR analytical workloads into SSI simulator workloads "
          f"({max_attempts} attempt(s) in DB) in: {output_dir}")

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

            if txn_name == "SR-Txn":
                weight_per_region = proportion / float(num_regions)
                for r in range(num_regions):
                    cat = {
                        "weight": weight_per_region,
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
                cat = {
                    "weight": proportion,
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

        ssi_workload = {
            "name": wl_name,
            "min_simulation_duration_ms": 10000.0,
            "txn_per_second": float(tps),
            "num_regions": num_regions,
            "restart_aborted_txns": True,
            "wrtt_ms": float(wrtt_ms),
            "max_attempts_in_db": max_attempts,
            "read_time_ms": 6.0,
            "write_time_ms": 6.0,
            "compute_time_ms": 6.0,
            "tables": tables,
            "categories": categories
        }

        out_path = os.path.join(output_dir, w_file)
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(ssi_workload, f, indent=2)

    print("SRR SSI workload generation complete.")

if __name__ == "__main__":
    main()

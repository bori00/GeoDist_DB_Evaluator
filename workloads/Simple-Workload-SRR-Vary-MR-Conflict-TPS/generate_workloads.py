import os
import json
import sys

def generate():
    tps_values = [10, 100, 1000, 10000, 100000, 1000000]
    conflict_probs = [0.0, 0.001, 0.01, 0.02, 0.03, 0.05, 0.08, 0.1, 0.2, 0.5]
    mr_percentages = [0, 1, 2, 5, 8, 10, 20, 40, 60, 80]

    # Default output dir is the script's directory
    default_dir = os.path.dirname(os.path.realpath(__file__))
    
    # Allow overriding output dir via command line argument
    output_dir = sys.argv[1] if len(sys.argv) > 1 else default_dir

    try:
        os.makedirs(output_dir, exist_ok=True)
    except PermissionError as e:
        print(f"\n[ERROR] Permission denied when trying to access or create directory: '{output_dir}'")
        print("This typically happens if the codebase is mounted in a docker container/VM under a directory you don't own (e.g., at '/workloads').")
        print("\nTo resolve this, you can:")
        print("1. Run the script on the host system instead of inside the container.")
        print("2. Run the script inside the container using a writeable path as an argument, e.g.:")
        print(f"   python3 {os.path.basename(__file__)} /tmp/Simple-Workload-Vary-MR-Conflict-TPS")
        print("3. Check and adjust the ownership/permissions of the mount on the host machine.\n")
        sys.exit(1)

    filenames = []

    for tps in tps_values:
        for p in conflict_probs:
            for mr_pct in mr_percentages:
                mr_fraction = mr_pct / 100.0
                sr_fraction = (1.0 - mr_fraction) / 3.0

                p_str = str(p)
                
                wl_name = f"simple_workload_{tps}tps_{p_str}conflict_{mr_pct}MR"
                filename = f"{wl_name}.json"
                filepath = os.path.join(output_dir, filename)
                filenames.append(filename)

                workload_data = {
                    "name": wl_name,
                    "db_size": {
                        "region_count": 3,
                        "keys_per_region_count": 100000
                    },
                    "txn_per_second": tps,
                    "txn_types": [
                        {
                            "name": "SR-Txn-0",
                            "proportion": sr_fraction,
                            "distribution": "SR",
                            "locality": "Home",
                            "replication": "SRR",
                            "access_type": "RW"
                        },
                        {
                            "name": "SR-Txn-1",
                            "proportion": sr_fraction,
                            "distribution": "SR",
                            "locality": "Home",
                            "replication": "SRR",
                            "access_type": "RW"
                        },
                        {
                            "name": "SR-Txn-2",
                            "proportion": sr_fraction,
                            "distribution": "SR",
                            "locality": "Home",
                            "replication": "SRR",
                            "access_type": "RW"
                        },
                        {
                            "name": "MR-Txn",
                            "proportion": mr_fraction,
                            "distribution": "MR",
                            "locality": "Home",
                            "replication": "SRR",
                            "access_type": "RW"
                        }
                    ],
                    "injected_conflict_matrix": [
                        # Row 0: SR-Txn-0
                        [
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p}
                        ],
                        # Row 1: SR-Txn-1
                        [
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p}
                        ],
                        # Row 2: SR-Txn-2
                        [
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": 0.0, "prob_wr": 0.0, "prob_ww": 0.0},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p}
                        ],
                        # Row 3: MR-Txn
                        [
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p},
                            {"prob_rw": p, "prob_wr": p, "prob_ww": p}
                        ]
                    ]
                }

                with open(filepath, "w") as f:
                    json.dump(workload_data, f, indent=2)

    # Generate config.json listing all files
    config_data = {
        "environment": {
            "in_region_txn_read_time_ms": 6,
            "in_region_txn_write_time_ms": 6,
            "compute_time_ms": 6,
            "wrtt_ms": 200
        },
        "latency_output_filepath": "latency_results_WRTT200ms.csv",
        "conflict_output_filepath": "conflict_results_WRTT200ms.csv",
        "abort_output_filepath": "abort_probability_results_WRTT200ms.csv",
        "workload_filepaths": filenames,
        "models": [
            "DSQL",
            "SpannerNetworkingOnly",
            "SpannerWithStallTime",
            "CockroachNetworkingOnly",
            "CockroachWithCC"
        ]
    }
    config_filepath = os.path.join(output_dir, "config_WRTT200ms.json")
    with open(config_filepath, "w") as f:
        json.dump(config_data, f, indent=2)

if __name__ == "__main__":
    generate()
    print("Workloads and config generated successfully!")

import os
import json

def generate():
    tps_values = [10, 100, 1000, 10000, 100000, 1000000]
    conflict_probs = [0.0, 0.001, 0.01, 0.02, 0.03, 0.05, 0.08, 0.1, 0.2, 0.5]
    mr_percentages = [0, 1, 2, 5, 8, 10, 20, 40, 60, 80]

    output_dir = "/home/bori/Documents/Thesis/GeoDist_DB_Evaluator/workloads/Simple-Workload-Vary-MR-Conflict-TPS"
    os.makedirs(output_dir, exist_ok=True)

    for tps in tps_values:
        for p in conflict_probs:
            for mr_pct in mr_percentages:
                mr_fraction = mr_pct / 100.0
                sr_fraction = (1.0 - mr_fraction) / 3.0

                p_str = str(p)
                
                wl_name = f"simple_workload_{tps}tps_{p_str}conflict_{mr_pct}MR"
                filename = f"{wl_name}.json"
                filepath = os.path.join(output_dir, filename)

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

if __name__ == "__main__":
    generate()
    print("Workloads generated successfully!")

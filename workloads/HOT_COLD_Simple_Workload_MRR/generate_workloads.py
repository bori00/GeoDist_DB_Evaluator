import os
import json
import sys


def generate():
    tps_values = [1, 10, 100, 1000, 10000]
    mr_percentages = [0, 1, 5, 10, 50]
    hot_keys_totals = [100, 500, 1000, 5000, 10000, 100000, 1000000]


    # Default output dir is the script's directory
    default_dir = os.path.dirname(os.path.realpath(__file__))
    output_dir = sys.argv[1] if len(sys.argv) > 1 else default_dir


    os.makedirs(output_dir, exist_ok=True)


    filenames = []


    for tps in tps_values:
        for mr_pct in mr_percentages:
            for hot_total in hot_keys_totals:
                keys_per_region = hot_total // 3
                mr_fraction = mr_pct / 100.0
                sr_fraction = 1.0 - mr_fraction


                wl_name = f"simple_workload_{tps}tps_{hot_total}hot_{mr_pct}MR"
                filename = f"{wl_name}.json"
                filepath = os.path.join(output_dir, filename)
                filenames.append(filename)


                workload_data = {
                    "name": wl_name,
                    "db_size": {
                        "region_count": 3,
                        "tables": {
                            "Hot": {
                                "keys_per_region_count": keys_per_region
                            },
                            "Cold": {
                                "keys_per_region_count": 333333
                            }
                        }
                    },
                    "txn_per_second": tps,
                    "txn_types": [
                        {
                            "name": "SR-Txn",
                            "proportion": sr_fraction,
                            "distribution": "SR",
                            "locality": "Home",
                            "replication": "MRR",
                            "access_type": "RW",
                            "PerTablePattern": {
                                "tables": {
                                    "Hot": {
                                        "HomeRemoteRegionPattern": {
                                            "home_region_count": 1,
                                            "remote_region_count": 0,
                                            "home_region_is_region_X": True,
                                            "home_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            }
                                        }
                                    },
                                    "Cold": {
                                        "HomeRemoteRegionPattern": {
                                            "home_region_count": 1,
                                            "remote_region_count": 0,
                                            "home_region_is_region_X": True,
                                            "home_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        },
                        {
                            "name": "MR-Txn",
                            "proportion": mr_fraction,
                            "distribution": "MR",
                            "locality": "Home",
                            "replication": "MRR",
                            "access_type": "RW",
                            "PerTablePattern": {
                                "tables": {
                                    "Hot": {
                                        "HomeRemoteRegionPattern": {
                                            "home_region_count": 1,
                                            "remote_region_count": 2,
                                            "home_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            },
                                            "remote_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            }
                                        }
                                    },
                                    "Cold": {
                                        "HomeRemoteRegionPattern": {
                                            "home_region_count": 1,
                                            "remote_region_count": 2,
                                            "home_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            },
                                            "remote_region_pattern": {
                                                "FixedUniformPattern": {
                                                    "read_key_count": 1,
                                                    "write_key_count": 1
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    ]
                }


                with open(filepath, "w") as f:
                    json.dump(workload_data, f, indent=2)


    # Generate config_WRTT100ms.json and config.json
    wrtt_values = [100]
    for wrtt in wrtt_values:
        config_data = {
            "environment": {
                "in_region_txn_read_time_ms": 6,
                "in_region_txn_write_time_ms": 6,
                "compute_time_ms": 6,
                "wrtt_ms": wrtt
            },
            "latency_output_filepath": f"latency_results_WRTT{wrtt}ms.csv",
            "conflict_output_filepath": f"conflict_results_WRTT{wrtt}ms.csv",
            "abort_output_filepath": f"abort_probability_results_WRTT{wrtt}ms.csv",
            "workload_filepaths": filenames,
            "models": [
                "SpannerNetworkingOnly",
                "SpannerWithCC"
            ]
        }
        config_filepath = os.path.join(output_dir, f"config_WRTT{wrtt}ms.json")
        with open(config_filepath, "w") as f:
            json.dump(config_data, f, indent=2)




    # Generate phase latencies configs
    phase_configs = {
        "config_for_phase_latencies.json": {
            "latency_phases_output_filepath": "latency_phases_results.csv",
            "models": ["SpannerNetworkingOnly"]
        },
        "config_for_phase_latencies_spanner.json": {
            "latency_phases_output_filepath": "latency_phases_results.csv",
            "models": ["SpannerNetworkingOnly"]
        },
        "config_for_phase_latencies_cockroach.json": {
            "latency_phases_output_filepath": "cockroach_latency_phases_results.csv",
            "models": ["CockroachNetworkingOnly"]
        },
        "config_for_phase_latencies_dsql.json": {
            "latency_phases_output_filepath": "latency_phases_results.csv",
            "models": ["DSQL"]
        },
        "config_for_phase_latencies_singleregion_spanner.json": {
            "latency_phases_output_filepath": "singleregionspanner_latency_phases_results.csv",
            "models": ["SingleRegionSpanner"]
        }
    }


    for cfg_name, cfg_vals in phase_configs.items():
        config_phase_data = {
            "environment": {
                "in_region_txn_read_time_ms": 6,
                "in_region_txn_write_time_ms": 6,
                "compute_time_ms": 6,
                "wrtt_ms": 100
            },
            "latency_phases_output_filepath": cfg_vals["latency_phases_output_filepath"],
            "workload_filepaths": filenames,
            "models": cfg_vals["models"]
        }
        config_phase_filepath = os.path.join(output_dir, cfg_name)
        with open(config_phase_filepath, "w") as f:
            json.dump(config_phase_data, f, indent=2)


if __name__ == "__main__":
    generate()
    print(f"Workload files and configs generated successfully!")


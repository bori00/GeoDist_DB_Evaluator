#!/bin/bash

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 <tps> <warehouse_count>"
    exit 1
fi

TPS=$1
W=$2

# Compute table keys_per_region_count
# Region count is fixed to 3
WAREHOUSE=$(( W ))
DISTRICT=$(( W * 10 ))
CUSTOMER=$(( W * 30000 ))
STOCK=$(( W * 100000 ))
ORDERS=$(( W * 30000 ))
NEW_ORDER=$(( W * 9000 ))
ORDER_LINE=$(( W * 300000 ))
HISTORY=$(( W * 30000 ))

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_FILE="${DIR}/tpcc_workload_${TPS}tps_${W}W.json"

cat > "$OUT_FILE" <<EOF
{
  "name": "TPCC-style-workload-${TPS}tps-${W}W",
  "db_size": {
    "region_count": 3,
    "tables": {
      "Item": {
        "keys_per_region_count": 33333
      },
      "Warehouse": {
        "keys_per_region_count": ${WAREHOUSE}
      },
      "District": {
        "keys_per_region_count": ${DISTRICT}
      },
      "Customer": {
        "keys_per_region_count": ${CUSTOMER}
      },
      "Stock": {
        "keys_per_region_count": ${STOCK}
      },
      "Orders": {
        "keys_per_region_count": ${ORDERS}
      },
      "New-Order": {
        "keys_per_region_count": ${NEW_ORDER}
      },
      "Order-Line": {
        "keys_per_region_count": ${ORDER_LINE}
      },
      "History": {
        "keys_per_region_count": ${HISTORY}
      }
    }
  },
  "txn_per_second": ${TPS},
  "txn_types": [
    {
      "name": "NewOrder-Home",
      "proportion": 0.45,
      "distribution": "SR",
      "locality": "Home",
      "replication": "SRR",
      "PerTablePattern": {
        "tables": {
          "Warehouse": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 0
                }
              }
            }
          },
          "District": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "Customer": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 0
                }
              }
            }
          },
          "Item": {
            "GlobalPattern": {
              "read_key_count": 10,
              "write_key_count": 0
            }
          },
          "Stock": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 10,
                  "write_key_count": 10
                }
              }
            }
          }
        }
      }
    },
    {
      "name": "NewOrder-Remote",
      "proportion": 0.05,
      "distribution": "MR",
      "locality": "Home",
      "replication": "SRR",
      "PerTablePattern": {
        "tables": {
          "Warehouse": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 0
                }
              }
            }
          },
          "District": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "Customer": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 0
                }
              }
            }
          },
          "Item": {
            "GlobalPattern": {
              "read_key_count": 10,
              "write_key_count": 0
            }
          },
          "Stock": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 1,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 9,
                  "write_key_count": 9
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
    },
    {
      "name": "Payment-CustomerLocal",
      "proportion": 0.425,
      "distribution": "SR",
      "locality": "Home",
      "replication": "SRR",
      "PerTablePattern": {
        "tables": {
          "Warehouse": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "District": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "Customer": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 3,
                  "write_key_count": 1
                }
              }
            }
          }
        }
      }
    },
    {
      "name": "Payment-CustomerRemote",
      "proportion": 0.075,
      "distribution": "MR",
      "locality": "Home",
      "replication": "SRR",
      "PerTablePattern": {
        "tables": {
          "Warehouse": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "District": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_is_region_X": true,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 1,
                  "write_key_count": 1
                }
              }
            }
          },
          "Customer": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 0,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 3,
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
EOF

echo "Generated TPC-C workload: ${OUT_FILE}"

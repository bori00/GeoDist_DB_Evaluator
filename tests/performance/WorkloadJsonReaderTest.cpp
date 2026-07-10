//
// Created by bori on 6/28/26.
//

#include <gtest/gtest.h>
#include "WorkloadJsonReader.h"
#include "TxnDataAccessPattern.h"
#include "TxnRegionalDataAccessPattern.h"
#include <fstream>
#include <cstdio>

namespace performance {

TEST(WorkloadJsonReaderTest, ReadValidWorkload) {
    const std::string filename = "test_valid_workload.json";
    std::ofstream file(filename);
    file << R"({
  "name": "test_valid_workload",
  "db_size": {
    "region_count": 3,
    "keys_per_region_count": 100
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "proportion": 0.4,
      "distribution": "SR",
      "locality": "Home",
      "replication": "SRR",
      "HomeRemoteRegionPattern": {
        "home_region_count": 1,
        "remote_region_count": 0,
        "home_region_pattern": {
          "FixedUniformPattern": {
            "read_key_count": 2,
            "write_key_count": 3
          }
        },
        "remote_region_pattern": {
          "FixedUniformPattern": {
            "read_key_count": 0,
            "write_key_count": 0
          }
        }
      }
    },
    {
      "proportion": 0.6,
      "distribution": "MR",
      "locality": "Remote",
      "replication": "MRR",
      "HomeRemoteRegionPattern": {
        "home_region_count": 1,
        "remote_region_count": 1,
        "home_region_pattern": {
          "FixedUniformPattern": {
            "read_key_count": 1,
            "write_key_count": 1
          }
        },
        "remote_region_pattern": {
          "FixedUniformPattern": {
            "read_key_count": 2,
            "write_key_count": 2
          }
        }
      }
    }
  ]
})";
    file.close();

    auto workload = WorkloadJsonReader::ReadWorkload(filename);
    std::remove(filename.c_str());

    ASSERT_NE(workload, nullptr);
    EXPECT_EQ(workload->name, "test_valid_workload");
    EXPECT_EQ(workload->db_size->kRegionCount, 3);
    auto global_db = dynamic_cast<const GlobalDBSize*>(workload->db_size.get());
    ASSERT_NE(global_db, nullptr);
    EXPECT_EQ(global_db->kKeysPerRegionCount, 100);

    EXPECT_EQ(workload->workload->kTxnPerSecond, 100);
    ASSERT_EQ(workload->workload->kTxnTypes.size(), 2);

    // Type 0
    EXPECT_DOUBLE_EQ(workload->workload->kTxnTypes[0].kProportion, 0.4);
    EXPECT_EQ(workload->workload->kTxnTypes[0].kTxnType.kTxnGeoCategory.kDistribution, TxnDataDistribution::SR);
    EXPECT_EQ(workload->workload->kTxnTypes[0].kTxnType.kTxnGeoCategory.kLocality, TransactionLocality(TransactionLocality::Home));
    EXPECT_EQ(workload->workload->kTxnTypes[0].kTxnType.kTxnGeoCategory.kDataReplication, TransactionDataReplication(TransactionDataReplication::SRR));

    auto* pat0 = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(workload->workload->kTxnTypes[0].kTxnType.kTxnDataAccessPattern.get());
    ASSERT_NE(pat0, nullptr);
    EXPECT_EQ(pat0->kHomeRegionCount, 1);
    EXPECT_EQ(pat0->kRemoteRegionCount, 0);

    auto* home_pat0 = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(pat0->kHomeRegionDataAccessPattern.get());
    ASSERT_NE(home_pat0, nullptr);
    EXPECT_EQ(home_pat0->kReadKeyCount, 2);
    EXPECT_EQ(home_pat0->kWriteKeyCount, 3);

    // Type 1
    EXPECT_DOUBLE_EQ(workload->workload->kTxnTypes[1].kProportion, 0.6);
    EXPECT_EQ(workload->workload->kTxnTypes[1].kTxnType.kTxnGeoCategory.kDistribution, TxnDataDistribution::MR);
    EXPECT_EQ(workload->workload->kTxnTypes[1].kTxnType.kTxnGeoCategory.kLocality, TransactionLocality(TransactionLocality::Remote));
    EXPECT_EQ(workload->workload->kTxnTypes[1].kTxnType.kTxnGeoCategory.kDataReplication, TransactionDataReplication(TransactionDataReplication::MRR));

    auto* pat1 = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(workload->workload->kTxnTypes[1].kTxnType.kTxnDataAccessPattern.get());
    ASSERT_NE(pat1, nullptr);
    EXPECT_EQ(pat1->kHomeRegionCount, 1);
    EXPECT_EQ(pat1->kRemoteRegionCount, 1);
}

TEST(WorkloadJsonReaderTest, InvalidFileThrows) {
    EXPECT_THROW(WorkloadJsonReader::ReadWorkload("nonexistent_file_name_12345.json"), std::runtime_error);
}

TEST(WorkloadJsonReaderTest, InvalidJsonThrows) {
    const std::string filename = "test_invalid_workload.json";
    std::ofstream file(filename);
    file << "{ invalid json }";
    file.close();

    EXPECT_THROW(WorkloadJsonReader::ReadWorkload(filename), std::exception);
    std::remove(filename.c_str());
}

TEST(WorkloadJsonReaderTest, IndividualFromJsonMethods) {
    // 1. TxnDataDistribution
    Json::Value dist_val("SR");
    auto dist = TxnDataDistribution::FromJson(dist_val);
    EXPECT_EQ(dist, TxnDataDistribution::SR);

    // 2. TransactionDataReplication
    Json::Value rep_val("MRR");
    auto rep = TransactionDataReplication::FromJson(rep_val);
    EXPECT_EQ(rep, TransactionDataReplication(TransactionDataReplication::MRR));

    // 3. TransactionLocality
    Json::Value loc_val("Home");
    auto loc = TransactionLocality::FromJson(loc_val);
    EXPECT_EQ(loc, TransactionLocality(TransactionLocality::Home));

    // 4. TxnGeoCategory
    Json::Value geo_val;
    geo_val["distribution"] = "MR";
    geo_val["locality"] = "Remote";
    geo_val["replication"] = "SRR";
    auto geo = TxnGeoCategory::FromJson(geo_val);
    EXPECT_EQ(geo.kDistribution, TxnDataDistribution::MR);
    EXPECT_EQ(geo.kLocality, TransactionLocality(TransactionLocality::Remote));
    EXPECT_EQ(geo.kDataReplication, TransactionDataReplication(TransactionDataReplication::SRR));

    // 5. FixedUniformTxnRegionalDataAccessPattern
    Json::Value reg_val;
    reg_val["read_key_count"] = 5;
    reg_val["write_key_count"] = 10;
    auto reg = FixedUniformTxnRegionalDataAccessPattern::FromJson(reg_val);
    EXPECT_EQ(reg.kReadKeyCount, 5);
    EXPECT_EQ(reg.kWriteKeyCount, 10);

    // 6. TxnHomeRemoteRegionDataAccessPattern
    Json::Value pat_val;
    pat_val["home_region_count"] = 2;
    pat_val["remote_region_count"] = 3;
    
    Json::Value home_fields;
    home_fields["read_key_count"] = 1;
    home_fields["write_key_count"] = 2;
    Json::Value home_pat;
    home_pat["FixedUniformPattern"] = home_fields;
    pat_val["home_region_pattern"] = home_pat;
    
    Json::Value remote_fields;
    remote_fields["read_key_count"] = 3;
    remote_fields["write_key_count"] = 4;
    Json::Value remote_pat;
    remote_pat["FixedUniformPattern"] = remote_fields;
    pat_val["remote_region_pattern"] = remote_pat;

    auto pat = TxnHomeRemoteRegionDataAccessPattern::FromJson(pat_val);
    ASSERT_NE(pat, nullptr);
    EXPECT_EQ(pat->kHomeRegionCount, 2);
    EXPECT_EQ(pat->kRemoteRegionCount, 3);
}

TEST(WorkloadJsonReaderTest, TxnHomeRemoteRegionDataAccessPatternOptionalPatterns) {
    // Case 1: home_region_count is 0, home_region_pattern is missing.
    // remote_region_count is 0, remote_region_pattern is empty object.
    Json::Value pat_val;
    pat_val["home_region_count"] = 0;
    pat_val["remote_region_count"] = 0;
    pat_val["remote_region_pattern"] = Json::Value(Json::objectValue);

    auto pat = TxnHomeRemoteRegionDataAccessPattern::FromJson(pat_val);
    ASSERT_NE(pat, nullptr);
    EXPECT_EQ(pat->kHomeRegionCount, 0);
    EXPECT_EQ(pat->kRemoteRegionCount, 0);
    
    // Assert that we get default FixedUniformTxnRegionalDataAccessPattern with 0/0 keys
    auto* home_pat = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(pat->kHomeRegionDataAccessPattern.get());
    ASSERT_NE(home_pat, nullptr);
    EXPECT_EQ(home_pat->kReadKeyCount, 0);
    EXPECT_EQ(home_pat->kWriteKeyCount, 0);

    auto* remote_pat = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(pat->kRemoteRegionDataAccessPattern.get());
    ASSERT_NE(remote_pat, nullptr);
    EXPECT_EQ(remote_pat->kReadKeyCount, 0);
    EXPECT_EQ(remote_pat->kWriteKeyCount, 0);

    // Case 2: home_region_count is 1 (non-zero) and home_region_pattern is missing/empty should throw.
    Json::Value invalid_pat_val;
    invalid_pat_val["home_region_count"] = 1;
    invalid_pat_val["remote_region_count"] = 0;
    
    EXPECT_THROW({
        TxnHomeRemoteRegionDataAccessPattern::FromJson(invalid_pat_val);
    }, std::invalid_argument);
}

TEST(WorkloadJsonReaderTest, ParseGlobalPattern) {
    // 1. Parse TxnGlobalDataAccessPattern directly
    Json::Value global_val;
    global_val["read_key_count"] = 12;
    global_val["write_key_count"] = 24;

    auto global_pat = TxnGlobalDataAccessPattern::FromJson(global_val);
    ASSERT_NE(global_pat, nullptr);
    EXPECT_EQ(global_pat->kReadKeyCount, 12);
    EXPECT_EQ(global_pat->kWriteKeyCount, 24);
    EXPECT_EQ(global_pat->kAccessType, TxnAccessType::RW);

    // 2. Parse polymorphically inside TxnType::FromJson
    Json::Value txn_val;
    txn_val["distribution"] = "SR";
    txn_val["locality"] = "Home";
    txn_val["replication"] = "SRR";
    
    Json::Value pat_val;
    pat_val["read_key_count"] = 12;
    pat_val["write_key_count"] = 24;
    txn_val["GlobalPattern"] = pat_val;

    TxnType txn = TxnType::FromJson(txn_val);
    auto* parsed_pat = dynamic_cast<const TxnGlobalDataAccessPattern*>(txn.kTxnDataAccessPattern.get());
    ASSERT_NE(parsed_pat, nullptr);
    EXPECT_EQ(parsed_pat->kReadKeyCount, 12);
    EXPECT_EQ(parsed_pat->kWriteKeyCount, 24);
}

TEST(WorkloadJsonReaderTest, ParsePerTableWorkload) {
    const std::string filename = "test_per_table_workload.json";
    std::ofstream file(filename);
    file << R"({
  "name": "test_per_table_workload",
  "db_size": {
    "region_count": 3,
    "tables": {
      "users": {
        "keys_per_region_count": 100
      },
      "orders": {
        "keys_per_region_count": 50
      }
    }
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "proportion": 1.0,
      "distribution": "SR",
      "locality": "Home",
      "replication": "SRR",
      "PerTablePattern": {
        "tables": {
          "users": {
            "GlobalPattern": {
              "read_key_count": 5,
              "write_key_count": 2
            }
          },
          "orders": {
            "HomeRemoteRegionPattern": {
              "home_region_count": 1,
              "remote_region_count": 1,
              "home_region_pattern": {
                "FixedUniformPattern": {
                  "read_key_count": 2,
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
})";
    file.close();

    auto workload = WorkloadJsonReader::ReadWorkload(filename);
    std::remove(filename.c_str());

    ASSERT_NE(workload, nullptr);
    EXPECT_EQ(workload->name, "test_per_table_workload");
    EXPECT_EQ(workload->db_size->kRegionCount, 3);

    auto mt_db = dynamic_cast<const MultiTableDBSize*>(workload->db_size.get());
    ASSERT_NE(mt_db, nullptr);
    ASSERT_EQ(mt_db->table_sizes.size(), 2);
    
    auto it_users = mt_db->table_sizes.find("users");
    ASSERT_NE(it_users, mt_db->table_sizes.end());
    auto users_db = dynamic_cast<const GlobalDBSize*>(it_users->second.get());
    ASSERT_NE(users_db, nullptr);
    EXPECT_EQ(users_db->kRegionCount, 3);
    EXPECT_EQ(users_db->kKeysPerRegionCount, 100);

    auto it_orders = mt_db->table_sizes.find("orders");
    ASSERT_NE(it_orders, mt_db->table_sizes.end());
    auto orders_db = dynamic_cast<const GlobalDBSize*>(it_orders->second.get());
    ASSERT_NE(orders_db, nullptr);
    EXPECT_EQ(orders_db->kRegionCount, 3);
    EXPECT_EQ(orders_db->kKeysPerRegionCount, 50);

    EXPECT_EQ(workload->workload->kTxnPerSecond, 100);
    ASSERT_EQ(workload->workload->kTxnTypes.size(), 1);

    auto* pat = dynamic_cast<const TxnPerTableDataAccessPattern*>(workload->workload->kTxnTypes[0].kTxnType.kTxnDataAccessPattern.get());
    ASSERT_NE(pat, nullptr);
    ASSERT_EQ(pat->patterns.size(), 2);

    auto it_pat_users = pat->patterns.find("users");
    ASSERT_NE(it_pat_users, pat->patterns.end());
    auto users_pat = dynamic_cast<const TxnGlobalDataAccessPattern*>(it_pat_users->second.get());
    ASSERT_NE(users_pat, nullptr);
    EXPECT_EQ(users_pat->kReadKeyCount, 5);
    EXPECT_EQ(users_pat->kWriteKeyCount, 2);

    auto it_pat_orders = pat->patterns.find("orders");
    ASSERT_NE(it_pat_orders, pat->patterns.end());
    auto orders_pat = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(it_pat_orders->second.get());
    ASSERT_NE(orders_pat, nullptr);
    EXPECT_EQ(orders_pat->kHomeRegionCount, 1);
    EXPECT_EQ(orders_pat->kRemoteRegionCount, 1);
}

TEST(WorkloadJsonReaderTest, ReadTpccStyleWorkload) {
    const std::string filename = "workloads/TPCC-style-MRR/tpcc_workload_10tps_3W.json";
    auto workload = WorkloadJsonReader::ReadWorkload(filename);
    ASSERT_NE(workload, nullptr);
    EXPECT_EQ(workload->name, "TPCC-style-workload-10tps-3W");
    EXPECT_EQ(workload->db_size->kRegionCount, 3);
    EXPECT_EQ(workload->workload->kTxnPerSecond, 10);
    ASSERT_EQ(workload->workload->kTxnTypes.size(), 4);

    // NewOrder-Home
    EXPECT_DOUBLE_EQ(workload->workload->kTxnTypes[0].kProportion, 0.45);
    EXPECT_EQ(workload->workload->kTxnTypes[0].kTxnType.kTxnGeoCategory.kDistribution, TxnDataDistribution::SR);
    
    // NewOrder-Remote
    EXPECT_DOUBLE_EQ(workload->workload->kTxnTypes[1].kProportion, 0.05);
    EXPECT_EQ(workload->workload->kTxnTypes[1].kTxnType.kTxnGeoCategory.kDistribution, TxnDataDistribution::MR);
}

TEST(WorkloadJsonReaderTest, ReadTwoValueDistribution) {
    const std::string filename = "test_two_value_distribution.json";
    std::ofstream file(filename);
    file << R"({
  "name": "test_two_value_distribution",
  "db_size": {
    "region_count": 3,
    "keys_per_region_count": 100
  },
  "txn_per_second": 100,
  "txn_types": [
    {
      "proportion": 1.0,
      "distribution": {
        "read": "SR",
        "write": "MR"
      },
      "locality": "Home",
      "replication": "SRR",
      "HomeRemoteRegionPattern": {
        "home_region_count": 1,
        "remote_region_count": 1,
        "home_region_pattern": {
          "FixedUniformPattern": {
            "read_key_count": 2,
            "write_key_count": 3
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
  ]
})";
    file.close();

    auto workload = WorkloadJsonReader::ReadWorkload(filename);
    std::remove(filename.c_str());

    ASSERT_NE(workload, nullptr);
    ASSERT_EQ(workload->workload->kTxnTypes.size(), 1);
    
    const auto& dist = workload->workload->kTxnTypes[0].kTxnType.kTxnGeoCategory.kDistribution;
    EXPECT_EQ(dist.read_value, TxnDataDistribution::SR);
    EXPECT_EQ(dist.write_value, TxnDataDistribution::MR);

    auto* pat = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(workload->workload->kTxnTypes[0].kTxnType.kTxnDataAccessPattern.get());
    ASSERT_NE(pat, nullptr);
    EXPECT_EQ(pat->kHomeRegionCount, 1);
    EXPECT_EQ(pat->kRemoteRegionCount, 1);
}

TEST(WorkloadJsonReaderTest, ParseWorkloadWithInjectedConflictMatrix) {
    Json::Value workload_val;
    workload_val["txn_per_second"] = 50;

    Json::Value txn_a_val;
    txn_a_val["proportion"] = 0.6;
    txn_a_val["distribution"] = "SR";
    txn_a_val["locality"] = "Home";
    txn_a_val["replication"] = "SRR";
    txn_a_val["access_type"] = "RW";

    Json::Value txn_b_val;
    txn_b_val["proportion"] = 0.4;
    txn_b_val["distribution"] = "MR";
    txn_b_val["locality"] = "Remote";
    txn_b_val["replication"] = "SRR";
    txn_b_val["access_type"] = "RW";

    Json::Value txn_types_arr(Json::arrayValue);
    txn_types_arr.append(txn_a_val);
    txn_types_arr.append(txn_b_val);
    workload_val["txn_types"] = txn_types_arr;

    Json::Value matrix_val(Json::arrayValue);
    Json::Value row_0(Json::arrayValue);
    Json::Value cell_00, cell_01;
    cell_00["prob_rw"] = 0.1; cell_00["prob_wr"] = 0.1; cell_00["prob_ww"] = 0.3;
    cell_01["prob_rw"] = 0.4; cell_01["prob_wr"] = 0.5; cell_01["prob_ww"] = 0.6;
    row_0.append(cell_00);
    row_0.append(cell_01);

    Json::Value row_1(Json::arrayValue);
    Json::Value cell_10, cell_11;
    cell_10["prob_rw"] = 0.5; cell_10["prob_wr"] = 0.4; cell_10["prob_ww"] = 0.6;
    cell_11["prob_rw"] = 0.11; cell_11["prob_wr"] = 0.11; cell_11["prob_ww"] = 0.13;
    row_1.append(cell_10);
    row_1.append(cell_11);

    matrix_val.append(row_0);
    matrix_val.append(row_1);
    workload_val["injected_conflict_matrix"] = matrix_val;

    Workload workload = Workload::FromJson(workload_val);
    EXPECT_EQ(workload.kTxnPerSecond, 50);
    ASSERT_EQ(workload.kTxnTypes.size(), 2);
    EXPECT_EQ(workload.kTxnTypes[0].kProportion, 0.6);
    EXPECT_EQ(workload.kTxnTypes[1].kProportion, 0.4);
    EXPECT_EQ(workload.kTxnTypes[0].kTxnType.kTxnDataAccessPattern, nullptr);
    EXPECT_EQ(workload.kTxnTypes[1].kTxnType.kTxnDataAccessPattern, nullptr);

    ASSERT_TRUE(workload.kInjectedConflictMatrix.has_value());
    const auto& matrix = *workload.kInjectedConflictMatrix;
    EXPECT_DOUBLE_EQ(matrix[0][0].prob_rw, 0.1);
    EXPECT_DOUBLE_EQ(matrix[0][1].prob_wr, 0.5);
    EXPECT_DOUBLE_EQ(matrix[1][0].prob_ww, 0.6);
    EXPECT_DOUBLE_EQ(matrix[1][1].prob_rw, 0.11);
}

} // namespace performance

#pragma once
#include <vector>
#include <string>
#include "TxnType.h"
#include "DBSize.h"
#include <json/json.h>
#include <stdexcept>

namespace performance {

struct TxnTypeAndData {
    const TxnType kTxnType;
    const double kProportion;

    static TxnTypeAndData FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("TxnTypeAndData must be a JSON object");
        }
        if (!val.isMember("proportion") || !val["proportion"].isNumeric()) {
            throw std::invalid_argument("TxnTypeAndData missing numeric 'proportion'");
        }
        double proportion = val["proportion"].asDouble();
        TxnType txn_type = TxnType::FromJson(val);
        return {txn_type, proportion};
    }
};

class Workload {
public:
    Workload(int k_txn_per_second, const std::vector<TxnTypeAndData> &k_txn_types)
        : kTxnPerSecond(k_txn_per_second),
          kTxnTypes(k_txn_types) {
    }

    virtual ~Workload() = default;

    const int kTxnPerSecond;
    const std::vector<TxnTypeAndData> kTxnTypes;

    static Workload FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("Workload must be a JSON object");
        }
        if (!val.isMember("txn_per_second") || !val["txn_per_second"].isInt()) {
            throw std::invalid_argument("Workload missing integer 'txn_per_second'");
        }
        int txn_per_second = val["txn_per_second"].asInt();

        if (!val.isMember("txn_types") || !val["txn_types"].isArray()) {
            throw std::invalid_argument("Workload missing array 'txn_types'");
        }

        std::vector<TxnTypeAndData> txn_types;
        for (const auto& txn_val : val["txn_types"]) {
            txn_types.push_back(TxnTypeAndData::FromJson(txn_val));
        }

        return Workload(txn_per_second, txn_types);
    }
};

struct BenchmarkWorkload {
    std::string name;
    std::shared_ptr<const Workload> workload;
    std::shared_ptr<const DBSize> db_size;

    static BenchmarkWorkload FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("BenchmarkWorkload must be a JSON object");
        }
        if (!val.isMember("name") || !val["name"].isString()) {
            throw std::invalid_argument("BenchmarkWorkload missing string 'name'");
        }
        std::string name = val["name"].asString();

        if (!val.isMember("db_size") || !val["db_size"].isObject()) {
            throw std::invalid_argument("BenchmarkWorkload missing object 'db_size'");
        }
        auto db_size = DBSize::FromJson(val["db_size"]);

        auto workload = std::make_shared<const Workload>(Workload::FromJson(val));

        bool has_per_table_pattern = false;
        for (const auto& txn_type_data : workload->kTxnTypes) {
            if (dynamic_cast<const TxnPerTableDataAccessPattern*>(txn_type_data.kTxnType.kTxnDataAccessPattern.get()) != nullptr) {
                has_per_table_pattern = true;
                break;
            }
        }

        if (has_per_table_pattern) {
            if (dynamic_cast<const MultiTableDBSize*>(db_size.get()) == nullptr) {
                throw std::invalid_argument("Workload has a per-table access pattern, but the db_size is not defined per table (MultiTableDBSize)");
            }
        }

        return {name, std::move(workload), std::move(db_size)};
    }
};

}

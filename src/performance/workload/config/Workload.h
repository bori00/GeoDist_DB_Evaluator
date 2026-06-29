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
        const auto& db_size_val = val["db_size"];
        if (!db_size_val.isMember("region_count") || !db_size_val["region_count"].isInt() ||
            !db_size_val.isMember("keys_per_region_count") || !db_size_val["keys_per_region_count"].isInt()) {
            throw std::invalid_argument("db_size missing 'region_count' or 'keys_per_region_count'");
        }
        auto db_size = std::make_shared<const DBSize>(db_size_val["region_count"].asInt(), db_size_val["keys_per_region_count"].asInt());

        auto workload = std::make_shared<const Workload>(Workload::FromJson(val));

        return {name, std::move(workload), std::move(db_size)};
    }
};

}

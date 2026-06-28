//
// Created by bori on 6/26/26.
//

#pragma once
#include <vector>
#include "TxnType.h"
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

}

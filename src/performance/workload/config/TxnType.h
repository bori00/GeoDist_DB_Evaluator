//
// Created by bori on 6/25/26.
//

#pragma once

#include "TxnGeoCategory.h"
#include "TxnDataAccessPattern.h"
#include "assert.h"
#include <stdexcept>
#include <memory>
#include <json/json.h>
#include <optional>

namespace performance {

class TxnType {
public:
    TxnType(const TxnGeoCategory &k_txn_geo_category, std::shared_ptr<const AbstractTxnDataAccessPattern> k_txn_data_access_pattern, std::string k_name = "")
        : kName(std::move(k_name)),
          kTxnGeoCategory(k_txn_geo_category),
          kTxnDataAccessPattern(std::move(k_txn_data_access_pattern)),
          kInjectedAccessType(std::nullopt) {

        if (!kTxnDataAccessPattern) {
            throw std::invalid_argument("TxnDataAccessPattern cannot be null if access type is not specified");
        }

        auto* home_remote_access_pattern = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(kTxnDataAccessPattern.get());
        if (home_remote_access_pattern) {
            // Validation
            switch (kTxnGeoCategory.kDistribution) {
                case (TxnDataDistribution::Value::SR):
                    assert(home_remote_access_pattern->kHomeRegionCount + home_remote_access_pattern->kRemoteRegionCount == 1);
                    break;
                case (TxnDataDistribution::Value::MR):
                    assert(home_remote_access_pattern->kHomeRegionCount + home_remote_access_pattern->kRemoteRegionCount > 1);
                    break;
                default:
                    throw std::invalid_argument("Unknown data distribution type");
            }
        }
    }

    TxnType(const TxnGeoCategory &k_txn_geo_category, TxnAccessType access_type, std::string k_name = "")
        : kName(std::move(k_name)),
          kTxnGeoCategory(k_txn_geo_category),
          kTxnDataAccessPattern(nullptr),
          kInjectedAccessType(access_type) {}

    TxnAccessType GetAccessType() const {
        if (kInjectedAccessType.has_value()) {
            return *kInjectedAccessType;
        }
        if (kTxnDataAccessPattern) {
            return kTxnDataAccessPattern->kAccessType;
        }
        throw std::logic_error("TxnType has neither access pattern nor injected access type");
    }

    const std::string kName;
    const TxnGeoCategory kTxnGeoCategory;
    const std::shared_ptr<const AbstractTxnDataAccessPattern> kTxnDataAccessPattern;
    const std::optional<TxnAccessType> kInjectedAccessType;

    bool operator==(const TxnType& other) const {
        return kName == other.kName &&
               kTxnGeoCategory.kDistribution == other.kTxnGeoCategory.kDistribution &&
               kTxnGeoCategory.kDataReplication == other.kTxnGeoCategory.kDataReplication &&
               kTxnGeoCategory.kLocality == other.kTxnGeoCategory.kLocality &&
               kTxnDataAccessPattern == other.kTxnDataAccessPattern &&
               kInjectedAccessType == other.kInjectedAccessType;
    }

    static TxnType FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("TxnType must be a JSON object");
        }
        std::string name = "";
        if (val.isMember("name") && val["name"].isString()) {
            name = val["name"].asString();
        }

        TxnGeoCategory geo = TxnGeoCategory::FromJson(val);
        
        std::shared_ptr<AbstractTxnDataAccessPattern> access_pat = nullptr;
        if (val.isMember("HomeRemoteRegionPattern")) {
            access_pat = TxnHomeRemoteRegionDataAccessPattern::FromJson(val["HomeRemoteRegionPattern"]);
        } else if (val.isMember("GlobalPattern")) {
            access_pat = TxnGlobalDataAccessPattern::FromJson(val["GlobalPattern"]);
        } else if (val.isMember("PerTablePattern")) {
            access_pat = TxnPerTableDataAccessPattern::FromJson(val["PerTablePattern"]);
        }
        
        if (access_pat) {
            return TxnType(geo, std::move(access_pat), name);
        }

        if (!val.isMember("access_type") || !val["access_type"].isString()) {
            throw std::invalid_argument("TxnType missing both data access pattern and 'access_type'");
        }

        std::string at_str = val["access_type"].asString();
        TxnAccessType access_type;
        if (at_str == "RO") access_type = TxnAccessType::RO;
        else if (at_str == "WO") access_type = TxnAccessType::WO;
        else if (at_str == "RW") access_type = TxnAccessType::RW;
        else throw std::invalid_argument("Unknown access_type: " + at_str);
        
        return TxnType(geo, access_type, name);
    }
};

}

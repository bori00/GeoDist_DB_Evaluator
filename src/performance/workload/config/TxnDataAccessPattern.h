//
// Created by bori on 6/25/26.
//

#pragma once
#include "TxnRegionalDataAccessPattern.h"
#include <json/json.h>
#include <memory>
#include <stdexcept>

namespace performance {

class AbstractTxnDataAccessPattern {
public:
    virtual ~AbstractTxnDataAccessPattern() = default;

    AbstractTxnDataAccessPattern() : kAccessType(TxnAccessType::RO) {}

    explicit AbstractTxnDataAccessPattern(TxnAccessType access_type)
        : kAccessType(access_type) {}

    const TxnAccessType kAccessType;
};

class TxnHomeRemoteRegionDataAccessPattern : public AbstractTxnDataAccessPattern {
private:
    static TxnAccessType DetermineAccessType(
        int home_count, int remote_count,
        const AbstractTxnRegionalDataAccessPattern &home_pat,
        const AbstractTxnRegionalDataAccessPattern &remote_pat) {
        
        bool has_ro = false;
        bool has_wo = false;
        bool has_rw = false;
 
        if (home_count > 0) {
            if (home_pat.kAccessType == TxnAccessType::RO) has_ro = true;
            else if (home_pat.kAccessType == TxnAccessType::WO) has_wo = true;
            else if (home_pat.kAccessType == TxnAccessType::RW) has_rw = true;
        }
        if (remote_count > 0) {
            if (remote_pat.kAccessType == TxnAccessType::RO) has_ro = true;
            else if (remote_pat.kAccessType == TxnAccessType::WO) has_wo = true;
            else if (remote_pat.kAccessType == TxnAccessType::RW) has_rw = true;
        }
 
        if (has_rw || (has_ro && has_wo)) {
            return TxnAccessType::RW;
        }
        if (has_wo) {
            return TxnAccessType::WO;
        }
        return TxnAccessType::RO;
    }
 
public:
    TxnHomeRemoteRegionDataAccessPattern(int k_home_region_count, int k_remote_region_count,
        const AbstractTxnRegionalDataAccessPattern &k_home_region_data_access_pattern,
        const AbstractTxnRegionalDataAccessPattern &k_remote_region_data_access_pattern)
        : AbstractTxnDataAccessPattern(DetermineAccessType(
              k_home_region_count, k_remote_region_count,
              k_home_region_data_access_pattern, k_remote_region_data_access_pattern)),
          kHomeRegionCount(k_home_region_count),
          kRemoteRegionCount(k_remote_region_count),
          kHomeRegionDataAccessPattern(k_home_region_data_access_pattern),
          kRemoteRegionDataAccessPattern(k_remote_region_data_access_pattern) {
    }
 
    const int kHomeRegionCount;
    const int kRemoteRegionCount;
    const AbstractTxnRegionalDataAccessPattern &kHomeRegionDataAccessPattern;
    const AbstractTxnRegionalDataAccessPattern &kRemoteRegionDataAccessPattern;

    static std::shared_ptr<TxnHomeRemoteRegionDataAccessPattern> FromJson(const Json::Value& val);
};

class JsonTxnHomeRemoteRegionDataAccessPattern : public TxnHomeRemoteRegionDataAccessPattern {
public:
    JsonTxnHomeRemoteRegionDataAccessPattern(
        int home_region_count, int remote_region_count,
        std::unique_ptr<FixedUniformTxnRegionalDataAccessPattern> home_pat,
        std::unique_ptr<FixedUniformTxnRegionalDataAccessPattern> remote_pat)
        : TxnHomeRemoteRegionDataAccessPattern(home_region_count, remote_region_count, *home_pat, *remote_pat),
          home_pat_(std::move(home_pat)),
          remote_pat_(std::move(remote_pat)) {
    }
private:
    std::unique_ptr<FixedUniformTxnRegionalDataAccessPattern> home_pat_;
    std::unique_ptr<FixedUniformTxnRegionalDataAccessPattern> remote_pat_;
};

inline std::shared_ptr<TxnHomeRemoteRegionDataAccessPattern> TxnHomeRemoteRegionDataAccessPattern::FromJson(const Json::Value& val) {
    if (!val.isObject()) {
        throw std::invalid_argument("TxnHomeRemoteRegionDataAccessPattern must be a JSON object");
    }

    int home_count = 0;
    int remote_count = 0;

    if (val.isMember("home_region_count")) {
        home_count = val["home_region_count"].asInt();
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("home_region_count")) {
        home_count = val["data_access_pattern"]["home_region_count"].asInt();
    } else {
        throw std::invalid_argument("Missing home_region_count");
    }

    if (val.isMember("remote_region_count")) {
        remote_count = val["remote_region_count"].asInt();
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("remote_region_count")) {
        remote_count = val["data_access_pattern"]["remote_region_count"].asInt();
    } else {
        throw std::invalid_argument("Missing remote_region_count");
    }

    Json::Value home_pat_val;
    if (val.isMember("home_region_pattern")) {
        home_pat_val = val["home_region_pattern"];
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("home_region_pattern")) {
        home_pat_val = val["data_access_pattern"]["home_region_pattern"];
    } else {
        throw std::invalid_argument("Missing home_region_pattern");
    }

    Json::Value remote_pat_val;
    if (val.isMember("remote_region_pattern")) {
        remote_pat_val = val["remote_region_pattern"];
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("remote_region_pattern")) {
        remote_pat_val = val["data_access_pattern"]["remote_region_pattern"];
    } else {
        throw std::invalid_argument("Missing remote_region_pattern");
    }

    if (!home_pat_val.isObject() || !home_pat_val.isMember("FixedUniformPattern")) {
        throw std::invalid_argument("home_region_pattern must contain a class type indicator (e.g. 'FixedUniformPattern')");
    }
    if (!remote_pat_val.isObject() || !remote_pat_val.isMember("FixedUniformPattern")) {
        throw std::invalid_argument("remote_region_pattern must contain a class type indicator (e.g. 'FixedUniformPattern')");
    }

    auto home_pat = std::make_unique<FixedUniformTxnRegionalDataAccessPattern>(
        FixedUniformTxnRegionalDataAccessPattern::FromJson(home_pat_val["FixedUniformPattern"])
    );
    auto remote_pat = std::make_unique<FixedUniformTxnRegionalDataAccessPattern>(
        FixedUniformTxnRegionalDataAccessPattern::FromJson(remote_pat_val["FixedUniformPattern"])
    );

    return std::make_shared<JsonTxnHomeRemoteRegionDataAccessPattern>(
        home_count, remote_count, std::move(home_pat), std::move(remote_pat)
    );
}

}

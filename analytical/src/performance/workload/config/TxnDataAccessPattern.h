//
// Created by bori on 6/25/26.
//

#pragma once
#include "TxnRegionalDataAccessPattern.h"
#include <json/json.h>
#include <memory>
#include <stdexcept>
#include <map>
#include <string>
#include <set>

#include <cassert>

namespace performance {

class AbstractTxnDataAccessPattern {
public:
    virtual ~AbstractTxnDataAccessPattern() = default;

    AbstractTxnDataAccessPattern() : kAccessType(TxnAccessType::RO) {}

    explicit AbstractTxnDataAccessPattern(TxnAccessType access_type)
        : kAccessType(access_type) {}

    const TxnAccessType kAccessType;

    virtual unsigned int GetTotalReadKeyCount() const = 0;
    virtual unsigned int GetTotalWriteKeyCount() const = 0;
};

class TxnGlobalDataAccessPattern : public AbstractTxnDataAccessPattern {
public:
    TxnGlobalDataAccessPattern(unsigned int k_read_key_count, unsigned int k_write_key_count)
        : AbstractTxnDataAccessPattern(
              (k_read_key_count > 0 && k_write_key_count > 0) ? TxnAccessType::RW :
              (k_write_key_count > 0) ? TxnAccessType::WO : TxnAccessType::RO
          ),
          kReadKeyCount(k_read_key_count),
          kWriteKeyCount(k_write_key_count) {}

    const unsigned int kReadKeyCount;
    const unsigned int kWriteKeyCount;

    unsigned int GetTotalReadKeyCount() const override {
        return kReadKeyCount;
    }
    unsigned int GetTotalWriteKeyCount() const override {
        return kWriteKeyCount;
    }

    static std::shared_ptr<TxnGlobalDataAccessPattern> FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("TxnGlobalDataAccessPattern must be a JSON object");
        }
        if (!val.isMember("read_key_count") || !val["read_key_count"].isUInt() ||
            !val.isMember("write_key_count") || !val["write_key_count"].isUInt()) {
            throw std::invalid_argument("TxnGlobalDataAccessPattern missing 'read_key_count' or 'write_key_count' as unsigned integers");
        }
        return std::make_shared<TxnGlobalDataAccessPattern>(
            val["read_key_count"].asUInt(),
            val["write_key_count"].asUInt()
        );
    }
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
        std::shared_ptr<const AbstractTxnRegionalDataAccessPattern> k_home_region_data_access_pattern,
        std::shared_ptr<const AbstractTxnRegionalDataAccessPattern> k_remote_region_data_access_pattern,
        bool k_home_region_is_region_X = false)
        : AbstractTxnDataAccessPattern(DetermineAccessType(
              k_home_region_count, k_remote_region_count,
              *k_home_region_data_access_pattern, *k_remote_region_data_access_pattern)),
          kHomeRegionCount(k_home_region_count),
          kRemoteRegionCount(k_remote_region_count),
          kHomeRegionIsRegionX(k_home_region_is_region_X),
          kHomeRegionDataAccessPattern(std::move(k_home_region_data_access_pattern)),
          kRemoteRegionDataAccessPattern(std::move(k_remote_region_data_access_pattern)) {
        if (kHomeRegionIsRegionX && kHomeRegionCount != 1) {
            throw std::invalid_argument("Only a home region can be marked as region X, and this can only happen if there is a single home region.");
        }
        assert(!kHomeRegionIsRegionX || kHomeRegionCount == 1);
    }
 
    const int kHomeRegionCount;
    const int kRemoteRegionCount;
    const bool kHomeRegionIsRegionX;
    const std::shared_ptr<const AbstractTxnRegionalDataAccessPattern> kHomeRegionDataAccessPattern;
    const std::shared_ptr<const AbstractTxnRegionalDataAccessPattern> kRemoteRegionDataAccessPattern;

    unsigned int GetTotalReadKeyCount() const override {
        unsigned int home_keys = 0;
        if (kHomeRegionDataAccessPattern) {
            if (const auto* p = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(kHomeRegionDataAccessPattern.get())) {
                home_keys = p->kReadKeyCount;
            }
        }
        unsigned int remote_keys = 0;
        if (kRemoteRegionDataAccessPattern) {
            if (const auto* p = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(kRemoteRegionDataAccessPattern.get())) {
                remote_keys = p->kReadKeyCount;
            }
        }
        return static_cast<unsigned int>(kHomeRegionCount) * home_keys + static_cast<unsigned int>(kRemoteRegionCount) * remote_keys;
    }

    unsigned int GetTotalWriteKeyCount() const override {
        unsigned int home_keys = 0;
        if (kHomeRegionDataAccessPattern) {
            if (const auto* p = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(kHomeRegionDataAccessPattern.get())) {
                home_keys = p->kWriteKeyCount;
            }
        }
        unsigned int remote_keys = 0;
        if (kRemoteRegionDataAccessPattern) {
            if (const auto* p = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(kRemoteRegionDataAccessPattern.get())) {
                remote_keys = p->kWriteKeyCount;
            }
        }
        return static_cast<unsigned int>(kHomeRegionCount) * home_keys + static_cast<unsigned int>(kRemoteRegionCount) * remote_keys;
    }

    static std::shared_ptr<TxnHomeRemoteRegionDataAccessPattern> FromJson(const Json::Value& val);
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

    bool has_home_pat = false;
    Json::Value home_pat_val;
    if (val.isMember("home_region_pattern")) {
        home_pat_val = val["home_region_pattern"];
        has_home_pat = !home_pat_val.isNull() && !home_pat_val.empty();
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("home_region_pattern")) {
        home_pat_val = val["data_access_pattern"]["home_region_pattern"];
        has_home_pat = !home_pat_val.isNull() && !home_pat_val.empty();
    }

    std::shared_ptr<FixedUniformTxnRegionalDataAccessPattern> home_pat;
    if (has_home_pat) {
        if (!home_pat_val.isObject() || !home_pat_val.isMember("FixedUniformPattern")) {
            throw std::invalid_argument("home_region_pattern must contain a class type indicator (e.g. 'FixedUniformPattern')");
        }
        home_pat = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(
            FixedUniformTxnRegionalDataAccessPattern::FromJson(home_pat_val["FixedUniformPattern"])
        );
    } else {
        if (home_count > 0) {
            throw std::invalid_argument("Missing home_region_pattern for home_region_count > 0");
        }
        home_pat = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    }

    bool has_remote_pat = false;
    Json::Value remote_pat_val;
    if (val.isMember("remote_region_pattern")) {
        remote_pat_val = val["remote_region_pattern"];
        has_remote_pat = !remote_pat_val.isNull() && !remote_pat_val.empty();
    } else if (val.isMember("data_access_pattern") && val["data_access_pattern"].isMember("remote_region_pattern")) {
        remote_pat_val = val["data_access_pattern"]["remote_region_pattern"];
        has_remote_pat = !remote_pat_val.isNull() && !remote_pat_val.empty();
    }

    std::shared_ptr<FixedUniformTxnRegionalDataAccessPattern> remote_pat;
    if (has_remote_pat) {
        if (!remote_pat_val.isObject() || !remote_pat_val.isMember("FixedUniformPattern")) {
            throw std::invalid_argument("remote_region_pattern must contain a class type indicator (e.g. 'FixedUniformPattern')");
        }
        remote_pat = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(
            FixedUniformTxnRegionalDataAccessPattern::FromJson(remote_pat_val["FixedUniformPattern"])
        );
    } else {
        if (remote_count > 0) {
            throw std::invalid_argument("Missing remote_region_pattern for remote_region_count > 0");
        }
        remote_pat = std::make_shared<FixedUniformTxnRegionalDataAccessPattern>(0, 0);
    }
    bool home_region_is_region_X = false;
    if (val.isMember("home_region_is_region_X")) {
        home_region_is_region_X = val["home_region_is_region_X"].asBool();
    } else if (val.isMember("home_region_is_region_x")) {
        home_region_is_region_X = val["home_region_is_region_x"].asBool();
    }

    return std::make_shared<TxnHomeRemoteRegionDataAccessPattern>(
        home_count, remote_count, std::move(home_pat), std::move(remote_pat), home_region_is_region_X
    );
}

class TxnPerTableDataAccessPattern : public AbstractTxnDataAccessPattern {
private:
    static TxnAccessType DetermineAccessType(const std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>>& patterns) {
        bool has_ro = false;
        bool has_wo = false;
        bool has_rw = false;
        for (const auto& pair : patterns) {
            if (!pair.second) continue;
            if (pair.second->kAccessType == TxnAccessType::RW) has_rw = true;
            else if (pair.second->kAccessType == TxnAccessType::RO) has_ro = true;
            else if (pair.second->kAccessType == TxnAccessType::WO) has_wo = true;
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
    explicit TxnPerTableDataAccessPattern(std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> patterns)
        : AbstractTxnDataAccessPattern(DetermineAccessType(patterns)),
          patterns(std::move(patterns)) {}

    const std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> patterns;

    unsigned int GetTotalReadKeyCount() const override {
        unsigned int total = 0;
        for (const auto& pair : patterns) {
            if (pair.second) {
                total += pair.second->GetTotalReadKeyCount();
            }
        }
        return total;
    }

    unsigned int GetTotalWriteKeyCount() const override {
        unsigned int total = 0;
        for (const auto& pair : patterns) {
            if (pair.second) {
                total += pair.second->GetTotalWriteKeyCount();
            }
        }
        return total;
    }

    static std::shared_ptr<TxnPerTableDataAccessPattern> FromJson(const Json::Value& val);
};

inline std::shared_ptr<TxnPerTableDataAccessPattern> TxnPerTableDataAccessPattern::FromJson(const Json::Value& val) {
    if (!val.isObject()) {
        throw std::invalid_argument("TxnPerTableDataAccessPattern must be a JSON object");
    }
    if (!val.isMember("tables") || !val["tables"].isObject()) {
        throw std::invalid_argument("TxnPerTableDataAccessPattern missing 'tables' object");
    }

    std::map<std::string, std::shared_ptr<const AbstractTxnDataAccessPattern>> patterns;
    const auto& tables_val = val["tables"];
    for (const auto& name : tables_val.getMemberNames()) {
        const auto& table_pat_val = tables_val[name];
        if (!table_pat_val.isObject()) {
            throw std::invalid_argument("Table pattern must be an object");
        }
        std::shared_ptr<AbstractTxnDataAccessPattern> access_pat;
        if (table_pat_val.isMember("HomeRemoteRegionPattern")) {
            access_pat = TxnHomeRemoteRegionDataAccessPattern::FromJson(table_pat_val["HomeRemoteRegionPattern"]);
        } else if (table_pat_val.isMember("GlobalPattern")) {
            access_pat = TxnGlobalDataAccessPattern::FromJson(table_pat_val["GlobalPattern"]);
        } else if (table_pat_val.isMember("PerTablePattern")) {
            access_pat = TxnPerTableDataAccessPattern::FromJson(table_pat_val["PerTablePattern"]);
        } else {
            throw std::invalid_argument("Table pattern JSON must contain a class type indicator (e.g., 'HomeRemoteRegionPattern', 'GlobalPattern')");
        }
        patterns[name] = std::move(access_pat);
    }
    return std::make_shared<TxnPerTableDataAccessPattern>(std::move(patterns));
}

}

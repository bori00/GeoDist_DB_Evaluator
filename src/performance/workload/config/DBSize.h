//
// Created by bori on 6/25/26.
//

#pragma once
#include <memory>
#include <string>
#include <map>
#include <json/json.h>
#include <stdexcept>
#include <cstdint>

namespace performance {

class DBSize {
public:
    explicit DBSize(int region_count) : kRegionCount(region_count) {}
    virtual ~DBSize() = 0;

    const int kRegionCount;

    static std::shared_ptr<const DBSize> FromJson(const Json::Value& val);
};

inline DBSize::~DBSize() = default;

class GlobalDBSize : public DBSize {
public:
    GlobalDBSize(int region_count, unsigned int keys_per_region)
        : DBSize(region_count),
          kKeysPerRegionCount(keys_per_region),
          kTotalKeysCount(static_cast<unsigned int>(region_count) * keys_per_region) {}

    const unsigned int kKeysPerRegionCount;
    const unsigned int kTotalKeysCount;
};

class MultiTableDBSize : public DBSize {
public:
    MultiTableDBSize(int region_count, std::map<std::string, std::shared_ptr<const DBSize>> table_sizes)
        : DBSize(region_count),
          table_sizes(std::move(table_sizes)) {
        for (const auto& pair : this->table_sizes) {
            if (pair.second && pair.second->kRegionCount != region_count) {
                throw std::invalid_argument("Table '" + pair.first + "' has a different region count than the database region count (" +
                                            std::to_string(pair.second->kRegionCount) + " vs " + std::to_string(region_count) + ")");
            }
        }
    }

    const std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
};

inline std::shared_ptr<const DBSize> DBSize::FromJson(const Json::Value& val) {
    if (!val.isObject()) {
        throw std::invalid_argument("db_size must be a JSON object");
    }
    if (!val.isMember("region_count") || !val["region_count"].isInt()) {
        throw std::invalid_argument("db_size missing 'region_count'");
    }
    int region_count = val["region_count"].asInt();

    if (val.isMember("keys_per_region_count")) {
        if (!val["keys_per_region_count"].isUInt()) {
            throw std::invalid_argument("db_size keys_per_region_count must be an unsigned integer");
        }
        return std::make_shared<const GlobalDBSize>(region_count, val["keys_per_region_count"].asUInt());
    } else if (val.isMember("tables")) {
        if (!val["tables"].isObject()) {
            throw std::invalid_argument("db_size 'tables' must be an object");
        }
        std::map<std::string, std::shared_ptr<const DBSize>> table_sizes;
        const auto& tables_val = val["tables"];
        for (const auto& name : tables_val.getMemberNames()) {
            const auto& t_val = tables_val[name];
            if (!t_val.isObject() || !t_val.isMember("keys_per_region_count") || !t_val["keys_per_region_count"].isUInt()) {
                throw std::invalid_argument("Table db_size must specify keys_per_region_count as an unsigned integer");
            }
            table_sizes[name] = std::make_shared<const GlobalDBSize>(region_count, t_val["keys_per_region_count"].asUInt());
        }
        return std::make_shared<const MultiTableDBSize>(region_count, std::move(table_sizes));
    } else {
        throw std::invalid_argument("db_size must specify either keys_per_region_count or tables map");
    }
}

}
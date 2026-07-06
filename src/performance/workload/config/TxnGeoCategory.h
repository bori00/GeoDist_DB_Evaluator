//
// Created by bori on 6/25/26.
//

#pragma once
#include <cstdint>
#include <json/json.h>
#include <stdexcept>
#include <string>

namespace performance {

class TxnDataDistribution
{
public:
    enum Value : uint8_t
    {
        SR, // Single Region
        MR, // Multi-Region
    };

    TxnDataDistribution() = default;
    constexpr TxnDataDistribution(Value distribution) : value(distribution) { }

    constexpr operator Value() const { return value; }

    explicit operator bool() const = delete;
    constexpr bool operator==(TxnDataDistribution a) const { return value == a.value; }
    constexpr bool operator!=(TxnDataDistribution a) const { return value != a.value; }
    constexpr bool operator==(Value a) const { return value == a; }
    constexpr bool operator!=(Value a) const { return value != a; }

    static TxnDataDistribution FromJson(const Json::Value& val) {
        if (!val.isString()) {
            throw std::invalid_argument("Distribution must be a string");
        }
        std::string s = val.asString();
        if (s == "SR") return SR;
        if (s == "MR") return MR;
        throw std::invalid_argument("Invalid distribution value: " + s);
    }

private:
    Value value;
};

class TransactionDataReplication
{
public:
    enum Value : uint8_t
    {
        SRR, // Single Region Replication
        MRR, // Multi-Region Replication
      };

    TransactionDataReplication() = default;
    constexpr TransactionDataReplication(Value replication) : value(replication) { }

    constexpr operator Value() const { return value; }

    explicit operator bool() const = delete;
    constexpr bool operator==(TransactionDataReplication a) const { return value == a.value; }
    constexpr bool operator!=(TransactionDataReplication a) const { return value != a.value; }
    constexpr bool operator==(Value a) const { return value == a; }
    constexpr bool operator!=(Value a) const { return value != a; }

    static TransactionDataReplication FromJson(const Json::Value& val) {
        if (!val.isString()) {
            throw std::invalid_argument("Replication must be a string");
        }
        std::string s = val.asString();
        if (s == "SRR") return SRR;
        if (s == "MRR") return MRR;
        throw std::invalid_argument("Invalid replication value: " + s);
    }

private:
    Value value;
};

class TransactionLocality
{
public:
    enum Value : uint8_t
    {
        Home, // At least one of the accessed shards is local. Local <=> the leader/adjudicator/... is in the "local" region.
        Remote, // No accessed shard is local
    };

    TransactionLocality() = default;
    constexpr TransactionLocality(Value replication) : value(replication) { }

    constexpr operator Value() const { return value; }

    explicit operator bool() const = delete;
    constexpr bool operator==(TransactionLocality a) const { return value == a.value; }
    constexpr bool operator!=(TransactionLocality a) const { return value != a.value; }

    static TransactionLocality FromJson(const Json::Value& val) {
        if (!val.isString()) {
            throw std::invalid_argument("Locality must be a string");
        }
        std::string s = val.asString();
        if (s == "Home") return Home;
        if (s == "Remote") return Remote;
        throw std::invalid_argument("Invalid locality value: " + s);
    }

private:
    Value value;
};


class TxnGeoCategory {
public:
    TxnGeoCategory(TxnDataDistribution k_distribution, TransactionLocality k_locality, TransactionDataReplication k_data_replication) :
        kDistribution(k_distribution), kLocality(k_locality), kDataReplication(k_data_replication) { }

    const TxnDataDistribution kDistribution;
    const TransactionDataReplication kDataReplication;
    const TransactionLocality kLocality;

    static TxnGeoCategory FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("TxnGeoCategory must be a JSON object");
        }
        if (val.isMember("geo_category")) {
            const auto& geo = val["geo_category"];
            return TxnGeoCategory(
                TxnDataDistribution::FromJson(geo["distribution"]),
                TransactionLocality::FromJson(geo["locality"]),
                TransactionDataReplication::FromJson(geo["replication"])
            );
        }
        return TxnGeoCategory(
            TxnDataDistribution::FromJson(val["distribution"]),
            TransactionLocality::FromJson(val["locality"]),
            TransactionDataReplication::FromJson(val["replication"])
        );
    }
};
}
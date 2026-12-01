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

    TxnDataDistribution() : read_value(SR), write_value(SR) {}
    constexpr TxnDataDistribution(Value read_val, Value write_val) : read_value(read_val), write_value(write_val) { }
    constexpr TxnDataDistribution(Value distribution) : read_value(distribution), write_value(distribution) { }

    constexpr operator Value() const { return write_value; }

    explicit operator bool() const = delete;
    constexpr bool operator==(TxnDataDistribution a) const {
        return read_value == a.read_value && write_value == a.write_value;
    }
    constexpr bool operator!=(TxnDataDistribution a) const {
        return !(*this == a);
    }
    constexpr bool operator<(TxnDataDistribution a) const {
        if (read_value != a.read_value) {
            return static_cast<int>(read_value) < static_cast<int>(a.read_value);
        }
        return static_cast<int>(write_value) < static_cast<int>(a.write_value);
    }
    constexpr bool operator==(Value a) const { return read_value == a && write_value == a; }
    constexpr bool operator!=(Value a) const { return !(*this == a); }

    std::string ToString() const {
        std::string r = (read_value == SR) ? "SR" : "MR";
        std::string w = (write_value == SR) ? "SR" : "MR";
        if (r == w) return r;
        return r + "-" + w;
    }

    static TxnDataDistribution FromJson(const Json::Value& val) {
        if (val.isString()) {
            std::string s = val.asString();
            Value v;
            if (s == "SR") v = SR;
            else if (s == "MR") v = MR;
            else throw std::invalid_argument("Invalid distribution value: " + s);
            return TxnDataDistribution(v, v);
        } else if (val.isObject()) {
            if (!val.isMember("read") || !val.isMember("write")) {
                throw std::invalid_argument("Distribution object must contain 'read' and 'write' keys");
            }
            std::string read_s = val["read"].asString();
            std::string write_s = val["write"].asString();
            Value r, w;
            if (read_s == "SR") r = SR;
            else if (read_s == "MR") r = MR;
            else throw std::invalid_argument("Invalid read distribution value: " + read_s);

            if (write_s == "SR") w = SR;
            else if (write_s == "MR") w = MR;
            else throw std::invalid_argument("Invalid write distribution value: " + write_s);

            return TxnDataDistribution(r, w);
        }
        throw std::invalid_argument("Distribution must be a string or an object");
    }

    Value read_value;
    Value write_value;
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
    constexpr bool operator==(Value a) const { return value == a; }
    constexpr bool operator!=(Value a) const { return value != a; }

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
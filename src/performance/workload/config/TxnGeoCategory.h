//
// Created by bori on 6/25/26.
//

#pragma once
#include <cstdint>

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
};
}
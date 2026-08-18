#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

struct SSIKey {
    std::string table_name;
    uint32_t region{0};
    uint32_t key_id{0};

    SSIKey(std::string name, uint32_t r, uint32_t id)
        : table_name(std::move(name)), region(r), key_id(id) {}

    bool operator<(const SSIKey& other) const {
        if (table_name != other.table_name) return table_name < other.table_name;
        if (region != other.region) return region < other.region;
        return key_id < other.key_id;
    }

    bool operator==(const SSIKey& other) const {
        return region == other.region && key_id == other.key_id && table_name == other.table_name;
    }
};

using Key = SSIKey;

namespace std {
template <>
struct hash<SSIKey> {
    size_t operator()(const SSIKey& k) const {
        size_t h1 = hash<string>{}(k.table_name);
        size_t seed = h1;
        seed ^= hash<uint32_t>{}(k.region) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        seed ^= hash<uint32_t>{}(k.key_id) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        return seed;
    }
};
}

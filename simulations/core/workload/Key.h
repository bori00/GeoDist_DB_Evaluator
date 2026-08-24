#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

// One key of one table in one region. Shared by all 5 simulators.

struct Key {
    std::string table_name;
    uint32_t region{0};
    uint32_t key_id{0};

    Key() = default;
    Key(std::string name, uint32_t r, uint32_t id)
        : table_name(std::move(name)), region(r), key_id(id) {}

    std::string ToString() const {
        return table_name + "_" + std::to_string(region) + "_" + std::to_string(key_id);
    }

    bool operator<(const Key& other) const {
        if (table_name != other.table_name) return table_name < other.table_name;
        if (region != other.region) return region < other.region;
        return key_id < other.key_id;
    }

    bool operator==(const Key& other) const {
        return region == other.region && key_id == other.key_id && table_name == other.table_name;
    }
};

namespace std {
template <>
struct hash<Key> {
    size_t operator()(const Key& k) const {
        size_t h1 = hash<string>{}(k.table_name);
        size_t seed = h1;
        seed ^= hash<uint32_t>{}(k.region) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        seed ^= hash<uint32_t>{}(k.key_id) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        return seed;
    }
};
}

#pragma once

#include <cstdint>
#include <string>
#include <utility>

struct DSQLKey {
    const std::string table_name;
    const uint32_t region;
    const uint32_t key_id;

    DSQLKey(std::string name, uint32_t r, uint32_t id)
        : table_name(std::move(name)), region(r), key_id(id) {}

    bool operator<(const DSQLKey& other) const {
        if (table_name != other.table_name) return table_name < other.table_name;
        if (region != other.region) return region < other.region;
        return key_id < other.key_id;
    }
};

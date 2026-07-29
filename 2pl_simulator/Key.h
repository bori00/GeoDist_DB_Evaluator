#pragma once

#include <cstdint>
#include <string>
#include <utility>

struct Key {
    const std::string table_name;
    const uint32_t region;
    const uint32_t key_id;

    Key(std::string name, uint32_t r, uint32_t id)
        : table_name(std::move(name)), region(r), key_id(id) {}
};

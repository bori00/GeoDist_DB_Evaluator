#pragma once

#include <cstdint>
#include <string>

struct Key {
    std::string table_name;
    uint32_t region;
    uint32_t key_id;
};

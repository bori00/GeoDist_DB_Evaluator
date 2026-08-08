#pragma once

#include <cstdint>

class DSQLTable {
public:
    uint32_t kNumKeysPerRegion;

    explicit DSQLTable(uint32_t num_keys_per_region = 0)
        : kNumKeysPerRegion(num_keys_per_region) {}
};

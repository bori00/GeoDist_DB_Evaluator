#pragma once

#include <cstdint>

class Table {
public:
    uint32_t kNumKeysPerRegion;

    explicit Table(uint32_t num_keys_per_region = 0)
        : kNumKeysPerRegion(num_keys_per_region) {}
};

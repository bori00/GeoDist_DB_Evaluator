#pragma once

#include <cstdint>

class SSITable {
public:
    uint32_t kNumKeysPerRegion;

    explicit SSITable(uint32_t num_keys_per_region = 0)
        : kNumKeysPerRegion(num_keys_per_region) {}
};

using Table = SSITable;

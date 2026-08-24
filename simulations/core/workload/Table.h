#pragma once

#include <cstdint>

// One table, described only by how many keys it holds per region.
// Shared by all 5 simulators.

class Table {
public:
    uint32_t kNumKeysPerRegion{0};

    explicit Table(uint32_t num_keys_per_region = 0)
        : kNumKeysPerRegion(num_keys_per_region) {}
};

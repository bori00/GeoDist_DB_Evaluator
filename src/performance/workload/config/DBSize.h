//
// Created by bori on 6/25/26.
//

#pragma once

namespace performance {

class DBSize {
public:
    DBSize(int k_region_count, int k_keys_per_region_count) :
        kRegionCount(k_region_count),
        kKeysPerRegionCount(k_keys_per_region_count),
        kTotalKeysCount(kRegionCount * kKeysPerRegionCount) {
    }

    const int kRegionCount;
    const int kKeysPerRegionCount;
    const int kTotalKeysCount;
};

}
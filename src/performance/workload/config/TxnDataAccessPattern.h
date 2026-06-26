//
// Created by bori on 6/25/26.
//

#pragma once
#include "TxnRegionalDataAccessPattern.h"

namespace performance {

class AbstractTxnDataAccessPattern {
public:
    virtual ~AbstractTxnDataAccessPattern() = default;
};

class TxnHomeRemoteRegionDataAccessPattern : public AbstractTxnDataAccessPattern {
public:
    TxnHomeRemoteRegionDataAccessPattern(int k_home_region_count, int k_remote_region_count,
        const AbstractTxnRegionalDataAccessPattern &k_home_region_data_access_pattern,
        const AbstractTxnRegionalDataAccessPattern &k_remote_region_data_access_pattern)
        : kHomeRegionCount(k_home_region_count),
          kRemoteRegionCount(k_remote_region_count),
          kHomeRegionDataAccessPattern(k_home_region_data_access_pattern),
          kRemoteRegionDataAccessPattern(k_remote_region_data_access_pattern) {
    }

    const int kHomeRegionCount;
    const int kRemoteRegionCount;
    const AbstractTxnRegionalDataAccessPattern &kHomeRegionDataAccessPattern;
    const AbstractTxnRegionalDataAccessPattern &kRemoteRegionDataAccessPattern;
};


}

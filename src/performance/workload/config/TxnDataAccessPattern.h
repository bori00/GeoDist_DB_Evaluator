//
// Created by bori on 6/25/26.
//

#pragma once
#include "TxnRegionalDataAccessPattern.h"

namespace performance {

class AbstractTxnDataAccessPattern {
public:
    virtual ~AbstractTxnDataAccessPattern() = default;

    AbstractTxnDataAccessPattern() : kAccessType(TxnAccessType::RO) {}

    explicit AbstractTxnDataAccessPattern(TxnAccessType access_type)
        : kAccessType(access_type) {}

    const TxnAccessType kAccessType;
};

class TxnHomeRemoteRegionDataAccessPattern : public AbstractTxnDataAccessPattern {
private:
    static TxnAccessType DetermineAccessType(
        int home_count, int remote_count,
        const AbstractTxnRegionalDataAccessPattern &home_pat,
        const AbstractTxnRegionalDataAccessPattern &remote_pat) {
        
        bool has_ro = false;
        bool has_wo = false;
        bool has_rw = false;

        if (home_count > 0) {
            if (home_pat.kAccessType == TxnAccessType::RO) has_ro = true;
            else if (home_pat.kAccessType == TxnAccessType::WO) has_wo = true;
            else if (home_pat.kAccessType == TxnAccessType::RW) has_rw = true;
        }
        if (remote_count > 0) {
            if (remote_pat.kAccessType == TxnAccessType::RO) has_ro = true;
            else if (remote_pat.kAccessType == TxnAccessType::WO) has_wo = true;
            else if (remote_pat.kAccessType == TxnAccessType::RW) has_rw = true;
        }

        if (has_rw || (has_ro && has_wo)) {
            return TxnAccessType::RW;
        }
        if (has_wo) {
            return TxnAccessType::WO;
        }
        return TxnAccessType::RO;
    }

public:
    TxnHomeRemoteRegionDataAccessPattern(int k_home_region_count, int k_remote_region_count,
        const AbstractTxnRegionalDataAccessPattern &k_home_region_data_access_pattern,
        const AbstractTxnRegionalDataAccessPattern &k_remote_region_data_access_pattern)
        : AbstractTxnDataAccessPattern(DetermineAccessType(
              k_home_region_count, k_remote_region_count,
              k_home_region_data_access_pattern, k_remote_region_data_access_pattern)),
          kHomeRegionCount(k_home_region_count),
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

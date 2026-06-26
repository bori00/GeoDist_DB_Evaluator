//
// Created by bori on 6/25/26.
//

#pragma once

#include "TxnGeoCategory.h"
#include "TxnDataAccessPattern.h"
#include "assert.h"
#include <stdexcept>



namespace performance {

class TxnType {
public:
    TxnType(TxnGeoCategory &k_txn_geo_category, const AbstractTxnDataAccessPattern &k_txn_data_access_pattern)
        : kTxnGeoCategory(k_txn_geo_category),
          kTxnDataAccessPattern(k_txn_data_access_pattern) {

        auto* home_remote_access_pattern = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(&k_txn_data_access_pattern);
        if (home_remote_access_pattern) {
            // Validation
            switch (kTxnGeoCategory.kDistribution) {
                case (TxnDataDistribution::Value::SR):
                    assert(home_remote_access_pattern->kHomeRegionCount + home_remote_access_pattern->kRemoteRegionCount == 1);
                    break;
                case (TxnDataDistribution::Value::MR):
                    assert(home_remote_access_pattern->kHomeRegionCount + home_remote_access_pattern->kRemoteRegionCount > 1);
                    break;
                default:
                    throw std::invalid_argument("Unknown data distribution type");
            }
        }
    }

    const TxnGeoCategory kTxnGeoCategory;
    const AbstractTxnDataAccessPattern kTxnDataAccessPattern;
};

}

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
    TxnType(TxnGeoCategory &k_txn_category, const TxnDataAccessPattern &k_txn_data_access_pattern)
        : kTxnGeoCategory(k_txn_category),
          kTxnDataAccessPattern(k_txn_data_access_pattern) {

        // Validation
        switch (kTxnGeoCategory.kDistribution) {
            case (TxnDataDistribution::Value::SR):
                assert(kTxnDataAccessPattern.kHomeRegionCount + kTxnDataAccessPattern.kRemoteRegionCount == 1);
                break;
            case (TxnDataDistribution::Value::MR):
                assert(kTxnDataAccessPattern.kHomeRegionCount + kTxnDataAccessPattern.kRemoteRegionCount > 1);
                break;
            default:
                throw std::invalid_argument("Unknown data distribution type");
        }
    }

    const TxnGeoCategory kTxnGeoCategory;
    const TxnDataAccessPattern kTxnDataAccessPattern;
};

}

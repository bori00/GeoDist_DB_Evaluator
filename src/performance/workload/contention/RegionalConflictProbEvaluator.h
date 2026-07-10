//
// Created by bori on 6/26/26.
//

#pragma once
#include <ConflictProbEvaluator.h>

namespace performance {

class RegionalConflictProbEvaluator {
public:
    static ConflictProbability Evaluate(const AbstractTxnRegionalDataAccessPattern &txn_pattern_blocker,
                                         const AbstractTxnRegionalDataAccessPattern &txn_pattern_blocked,
                                         unsigned int keys_per_region_count);

private:
    static ConflictProbability GetFixedUniform(const FixedUniformTxnRegionalDataAccessPattern &txn_blocker,
                                               const FixedUniformTxnRegionalDataAccessPattern &txn_blocked,
                                               unsigned int keys_per_region_count);
};

}
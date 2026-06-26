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
                                         int keys_per_region_count);

private:
    static ConflictProbability GetFixedUniform(const FixedUniformTxnRegionalDataAccessPattern &txn_blocker,
                                               const FixedUniformTxnRegionalDataAccessPattern &txn_blocked,
                                               int keys_per_region_count);

    static double GetProbOfKeyOverlap(int total_key_count, int key_set_1_count, int key_set_2_count);
};

}
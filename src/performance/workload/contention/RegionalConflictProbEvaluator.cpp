//
// Created by bori on 6/26/26.
//

#include "RegionalConflictProbEvaluator.h"
#include <TxnRegionalDataAccessPattern.h>
#include <stdexcept>
#include <boost/math/special_functions/binomial.hpp>

namespace performance {

ConflictProbability RegionalConflictProbEvaluator::Evaluate(
    const AbstractTxnRegionalDataAccessPattern &txn_pattern_blocker,
    const AbstractTxnRegionalDataAccessPattern &txn_pattern_blocked,
    int keys_per_region_count) {

    const auto *txn_blocker = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(&txn_pattern_blocker);
    const auto *txn_blocked = dynamic_cast<const FixedUniformTxnRegionalDataAccessPattern*>(&txn_pattern_blocked);

    if (txn_blocker == nullptr || txn_blocked == nullptr) {
        throw std::invalid_argument("Unsupported data access pattern type");
    }

    return GetFixedUniform(*txn_blocker, *txn_blocked, keys_per_region_count);
}

ConflictProbability RegionalConflictProbEvaluator::GetFixedUniform(
    const FixedUniformTxnRegionalDataAccessPattern &txn_blocker,
    const FixedUniformTxnRegionalDataAccessPattern &txn_blocked,
    int keys_per_region_count) {

    double prob_rw = GetProbOfKeyOverlap(keys_per_region_count, txn_blocker.kReadKeyCount, txn_blocked.kWriteKeyCount);
    double prob_wr = GetProbOfKeyOverlap(keys_per_region_count, txn_blocker.kWriteKeyCount, txn_blocked.kReadKeyCount);
    double prob_ww = GetProbOfKeyOverlap(keys_per_region_count, txn_blocker.kWriteKeyCount, txn_blocked.kWriteKeyCount);

    return ConflictProbability(prob_rw, prob_wr, prob_ww);
}

// TODO(bori00): verify overflow risk?
double RegionalConflictProbEvaluator::GetProbOfKeyOverlap(int total_key_count, int key_set_1_count, int key_set_2_count) {
    assert(total_key_count >= key_set_1_count);
    assert(total_key_count >= key_set_2_count);
    if (total_key_count - key_set_1_count < key_set_2_count) {
        return 1.0;
    }
    double no_overlap_combinations = boost::math::binomial_coefficient<double>(total_key_count - key_set_1_count, key_set_2_count);
    double total_combinations = boost::math::binomial_coefficient<double>(total_key_count, key_set_2_count);

    return 1 - (no_overlap_combinations / total_combinations);
}

}

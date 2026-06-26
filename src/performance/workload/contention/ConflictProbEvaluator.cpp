//
// Created by bori on 6/25/26.
//

#include "ConflictProbEvaluator.h"
#include <stdexcept>

namespace performance {
    ConflictProbability ConflictProbEvaluator::Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
        const AbstractTxnDataAccessPattern &txn_pattern_blocked,
        DBSize db_size) {
        
        const auto *txn_blocker = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(&txn_pattern_blocker);
        const auto *txn_blocked = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(&txn_pattern_blocked);

        if (txn_blocker == nullptr || txn_blocked == nullptr) {
            throw std::invalid_argument("Unsupported data access pattern type");
        }

        return GetHomeRemoteToHomeRemote(*txn_blocker, *txn_blocked, db_size);
    }

    ConflictProbability ConflictProbEvaluator::GetHomeRemoteToHomeRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                                   DBSize db_size) {
        // Empty function for txnHomeRemoteRegionDataAccessPattern
        return {0.0, 0.0, 0.0};
    }
}
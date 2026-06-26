//
// Created by bori on 6/25/26.
//

#pragma once

#include <TxnType.h>
#include <DBSize.h>

namespace performance {

/**
 * The first letter indicates the blocker,
 * the second letter the one that gets blocked when trying to access a resource.
 */
struct ConflictProbability {
    double prob_rw;
    double prob_wr;
    double prob_ww;
};

class ConflictProbEvaluator {
public:
    static ConflictProbability Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
                                         const AbstractTxnDataAccessPattern &txn_pattern_blocked,
                                         DBSize db_size);

private:
    static ConflictProbability GetHomeRemoteToHomeRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                   DBSize db_size);

    static ConflictProbability GetHomeToHome(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                   DBSize db_size);
    static ConflictProbability GetRemoteToRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                   DBSize db_size);
    static ConflictProbability GetHomeToRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                   DBSize db_size);
};

}
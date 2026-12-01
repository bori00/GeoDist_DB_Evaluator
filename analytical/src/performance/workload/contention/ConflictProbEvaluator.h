//
// Created by bori on 6/25/26.
//

#pragma once

#include <TxnType.h>
#include <DBSize.h>
#include <optional>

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
    friend class ConflictProbEvaluatorTest;
public:
    static ConflictProbability Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
                                         const AbstractTxnDataAccessPattern &txn_pattern_blocked,
                                         const DBSize& db_size);

    static ConflictProbability EvaluateAtLeastTwoKeys(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
                                                       const AbstractTxnDataAccessPattern &txn_pattern_blocked,
                                                       const DBSize& db_size);

private:
    static ConflictProbability Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
                                        const AbstractTxnDataAccessPattern &txn_pattern_blocked,
                                        const DBSize& db_size, std::optional<bool> X_regions_matching);

    static ConflictProbability GetHomeRemoteToHomeRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                   const DBSize& db_size, std::optional<bool> X_regions_matching);

    static ConflictProbability GetGlobalToGlobal(const TxnGlobalDataAccessPattern &txn_blocker,
                                                 const TxnGlobalDataAccessPattern &txn_blocked,
                                                 const DBSize& db_size);

    static ConflictProbability GetPerTableToPerTable(const TxnPerTableDataAccessPattern &txn_blocker,
                                                     const TxnPerTableDataAccessPattern &txn_blocked,
                                                     const DBSize& db_size);

    static double GetBinomial(int n, int k);
    static double GetOverlapProbability(int total_region_count, const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
        int home_home_overlap_count, int home_remote_overlap_count, int remote_home_overlap_count, int remote_remote_overlap_count,
        std::optional<bool> X_regions_matching);
};

}
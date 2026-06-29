//
// Created by bori on 6/25/26.
//

#include "ConflictProbEvaluator.h"
#include "RegionalConflictProbEvaluator.h"
#include <stdexcept>
#include <cmath>
#include <algorithm>
#include <bits/fs_fwd.h>
#include <boost/math/special_functions/binomial.hpp>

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
        int total_region_count = db_size.kRegionCount;
        int blocker_home_count = txn_blocker.kHomeRegionCount;
        int blocker_remote_count = txn_blocker.kRemoteRegionCount;
        int blocked_home_count = txn_blocked.kHomeRegionCount;
        int blocked_remote_count = txn_blocked.kRemoteRegionCount;

        // Evaluate regional conflict probabilities
        ConflictProbability p_hh = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kHomeRegionDataAccessPattern, *txn_blocked.kHomeRegionDataAccessPattern, db_size.kKeysPerRegionCount);
        ConflictProbability p_hr = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kHomeRegionDataAccessPattern, *txn_blocked.kRemoteRegionDataAccessPattern, db_size.kKeysPerRegionCount);
        ConflictProbability p_rh = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kRemoteRegionDataAccessPattern, *txn_blocked.kHomeRegionDataAccessPattern, db_size.kKeysPerRegionCount);
        ConflictProbability p_rr = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kRemoteRegionDataAccessPattern, *txn_blocked.kRemoteRegionDataAccessPattern, db_size.kKeysPerRegionCount);

        double total_no_conflict_rw = 0.0;
        double total_no_conflict_wr = 0.0;
        double total_no_conflict_ww = 0.0;

        for (int home_home_overlap_count = 0; home_home_overlap_count <= std::min(blocker_home_count, blocked_home_count); ++home_home_overlap_count) {
            for (int remote_home_overlap_count = 0; remote_home_overlap_count <= std::min(blocker_remote_count, blocked_home_count - home_home_overlap_count); ++remote_home_overlap_count) {
                for (int home_remote_overlap_count = 0; home_remote_overlap_count <= std::min(blocker_home_count - home_home_overlap_count, blocked_remote_count); ++home_remote_overlap_count) {
                    for (int remote_remote_overlap_count = 0; remote_remote_overlap_count <= std::min(blocker_remote_count - remote_home_overlap_count, blocked_remote_count - home_remote_overlap_count); ++remote_remote_overlap_count) {

                        double p_scenario = GetOverlapProbability(total_region_count, blocker_home_count, blocker_remote_count, blocked_home_count, blocked_remote_count, home_home_overlap_count, home_remote_overlap_count, remote_home_overlap_count, remote_remote_overlap_count);
                        if (p_scenario <= 0.0) continue;

                        total_no_conflict_rw += p_scenario * std::pow(1.0 - p_hh.prob_rw, home_home_overlap_count)
                                                    * std::pow(1.0 - p_hr.prob_rw, home_remote_overlap_count)
                                                    * std::pow(1.0 - p_rh.prob_rw, remote_home_overlap_count)
                                                    * std::pow(1.0 - p_rr.prob_rw, remote_remote_overlap_count);

                        total_no_conflict_wr += p_scenario * std::pow(1.0 - p_hh.prob_wr, home_home_overlap_count)
                                                    * std::pow(1.0 - p_hr.prob_wr, home_remote_overlap_count)
                                                    * std::pow(1.0 - p_rh.prob_wr, remote_home_overlap_count)
                                                    * std::pow(1.0 - p_rr.prob_wr, remote_remote_overlap_count);

                        total_no_conflict_ww += p_scenario * std::pow(1.0 - p_hh.prob_ww, home_home_overlap_count)
                                                    * std::pow(1.0 - p_hr.prob_ww, home_remote_overlap_count)
                                                    * std::pow(1.0 - p_rh.prob_ww, remote_home_overlap_count)
                                                    * std::pow(1.0 - p_rr.prob_ww, remote_remote_overlap_count);
                    }
                }
            }
        }

        return ConflictProbability(1.0 - total_no_conflict_rw, 1.0 - total_no_conflict_wr, 1.0 - total_no_conflict_ww);
    }

    double ConflictProbEvaluator::GetBinomial(int n, int k) {
        if (k < 0 || k > n || n < 0) {
            return 0.0;
        }
        return boost::math::binomial_coefficient<double>(n, k);
    }

    double ConflictProbEvaluator::GetOverlapProbability(int total_region_count, int blocker_home_count, int blocker_remote_count,
        int blocked_home_count, int blocked_remote_count,
        int home_home_overlap_count, int home_remote_overlap_count,
        int remote_home_overlap_count, int remote_remote_overlap_count) {

        double blocked_home_ways = GetBinomial(blocker_home_count, home_home_overlap_count) *
            GetBinomial(blocker_remote_count, remote_home_overlap_count) *
            GetBinomial(total_region_count - blocker_home_count - blocker_remote_count, blocked_home_count - home_home_overlap_count - remote_home_overlap_count);
        double blocked_remote_ways = GetBinomial(blocker_home_count - home_home_overlap_count, home_remote_overlap_count) *
            GetBinomial(blocker_remote_count - remote_home_overlap_count, remote_remote_overlap_count) *
            GetBinomial(total_region_count - blocker_home_count - blocker_remote_count - (blocked_home_count - home_home_overlap_count - remote_home_overlap_count)
                , blocked_remote_count - home_remote_overlap_count - remote_remote_overlap_count);

        double total_ways = GetBinomial(total_region_count, blocked_home_count) * GetBinomial(total_region_count - blocked_home_count, blocked_remote_count);

        return blocked_home_ways * blocked_remote_ways / total_ways;
    }
}
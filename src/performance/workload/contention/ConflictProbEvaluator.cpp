//
// Created by bori on 6/25/26.
//

#include "ConflictProbEvaluator.h"
#include "RegionalConflictProbEvaluator.h"
#include "contention_utils.h"
#include <stdexcept>
#include <cmath>
#include <algorithm>
#include "../../latency_and_abort/latency_utils.h"
#include <bits/fs_fwd.h>
#include <boost/math/special_functions/binomial.hpp>

namespace performance {
    ConflictProbability ConflictProbEvaluator::Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
        const AbstractTxnDataAccessPattern &txn_pattern_blocked,
        const DBSize& db_size) {
        return Evaluate(txn_pattern_blocker, txn_pattern_blocked, db_size, std::nullopt);
    }

    ConflictProbability ConflictProbEvaluator::EvaluateAtLeastTwoKeys(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
        const AbstractTxnDataAccessPattern &txn_pattern_blocked,
        const DBSize& db_size) {
        unsigned int blocker_reads = txn_pattern_blocker.GetTotalReadKeyCount();
        unsigned int blocker_writes = txn_pattern_blocker.GetTotalWriteKeyCount();
        unsigned int blocked_reads = txn_pattern_blocked.GetTotalReadKeyCount();
        unsigned int blocked_writes = txn_pattern_blocked.GetTotalWriteKeyCount();

        ConflictProbability single_key_prob = Evaluate(txn_pattern_blocker, txn_pattern_blocked, db_size);

        double prob_rw = (blocker_reads <= 1 || blocked_writes <= 1) ? 0.0 : single_key_prob.prob_rw * single_key_prob.prob_rw;
        double prob_wr = (blocker_writes <= 1 || blocked_reads <= 1) ? 0.0 : single_key_prob.prob_wr * single_key_prob.prob_wr;
        double prob_ww = (blocker_writes <= 1 || blocked_writes <= 1) ? 0.0 : single_key_prob.prob_ww * single_key_prob.prob_ww;

        return ConflictProbability{prob_rw, prob_wr, prob_ww};
    }

    ConflictProbability ConflictProbEvaluator::Evaluate(const AbstractTxnDataAccessPattern &txn_pattern_blocker,
                                    const AbstractTxnDataAccessPattern &txn_pattern_blocked,
                                    const DBSize& db_size, std::optional<bool> X_regions_matching) {
        const auto *hr_blocker = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(&txn_pattern_blocker);
        const auto *hr_blocked = dynamic_cast<const TxnHomeRemoteRegionDataAccessPattern*>(&txn_pattern_blocked);
        const auto *g_blocker = dynamic_cast<const TxnGlobalDataAccessPattern*>(&txn_pattern_blocker);
        const auto *g_blocked = dynamic_cast<const TxnGlobalDataAccessPattern*>(&txn_pattern_blocked);
        const auto *pt_blocker = dynamic_cast<const TxnPerTableDataAccessPattern*>(&txn_pattern_blocker);
        const auto *pt_blocked = dynamic_cast<const TxnPerTableDataAccessPattern*>(&txn_pattern_blocked);

        if (hr_blocker != nullptr && hr_blocked != nullptr) {
            return GetHomeRemoteToHomeRemote(*hr_blocker, *hr_blocked, db_size, X_regions_matching);
        }
        if (g_blocker != nullptr && g_blocked != nullptr) {
            return GetGlobalToGlobal(*g_blocker, *g_blocked, db_size);
        }
        if (pt_blocker != nullptr && pt_blocked != nullptr) {
            return GetPerTableToPerTable(*pt_blocker, *pt_blocked, db_size);
        }

        throw std::invalid_argument("Unsupported or mixed data access pattern types");
    }

    ConflictProbability ConflictProbEvaluator::GetGlobalToGlobal(const TxnGlobalDataAccessPattern &txn_blocker,
                                                                 const TxnGlobalDataAccessPattern &txn_blocked,
                                                                 const DBSize& db_size) {
        const auto* global_db = dynamic_cast<const GlobalDBSize*>(&db_size);
        if (!global_db) {
            throw std::invalid_argument("Expected GlobalDBSize when evaluating global access patterns");
        }
        unsigned int total_keys = global_db->kTotalKeysCount;
        double prob_rw = GetProbOfKeyOverlap(total_keys, txn_blocker.kReadKeyCount, txn_blocked.kWriteKeyCount);
        double prob_wr = GetProbOfKeyOverlap(total_keys, txn_blocker.kWriteKeyCount, txn_blocked.kReadKeyCount);
        double prob_ww = GetProbOfKeyOverlap(total_keys, txn_blocker.kWriteKeyCount, txn_blocked.kWriteKeyCount);

        return ConflictProbability(prob_rw, prob_wr, prob_ww);
    }

    ConflictProbability ConflictProbEvaluator::GetHomeRemoteToHomeRemote(const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
                                                                   const DBSize& db_size, std::optional<bool> X_regions_matching) {
        const auto* global_db = dynamic_cast<const GlobalDBSize*>(&db_size);
        if (!global_db) {
            throw std::invalid_argument("Expected GlobalDBSize when evaluating home-remote access patterns");
        }
        int total_region_count = db_size.kRegionCount;
        int blocker_home_count = txn_blocker.kHomeRegionCount;
        int blocker_remote_count = txn_blocker.kRemoteRegionCount;
        int blocked_home_count = txn_blocked.kHomeRegionCount;
        int blocked_remote_count = txn_blocked.kRemoteRegionCount;

        // Evaluate regional conflict probabilities
        ConflictProbability p_hh = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kHomeRegionDataAccessPattern, *txn_blocked.kHomeRegionDataAccessPattern, global_db->kKeysPerRegionCount);
        ConflictProbability p_hr = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kHomeRegionDataAccessPattern, *txn_blocked.kRemoteRegionDataAccessPattern, global_db->kKeysPerRegionCount);
        ConflictProbability p_rh = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kRemoteRegionDataAccessPattern, *txn_blocked.kHomeRegionDataAccessPattern, global_db->kKeysPerRegionCount);
        ConflictProbability p_rr = RegionalConflictProbEvaluator::Evaluate(
            *txn_blocker.kRemoteRegionDataAccessPattern, *txn_blocked.kRemoteRegionDataAccessPattern, global_db->kKeysPerRegionCount);

        double total_no_conflict_rw = 0.0;
        double total_no_conflict_wr = 0.0;
        double total_no_conflict_ww = 0.0;

        double total_p_scenario = 0.0;

        for (int home_home_overlap_count = 0; home_home_overlap_count <= std::min(blocker_home_count, blocked_home_count); ++home_home_overlap_count) {
            for (int remote_home_overlap_count = 0; remote_home_overlap_count <= std::min(blocker_remote_count, blocked_home_count - home_home_overlap_count); ++remote_home_overlap_count) {
                for (int home_remote_overlap_count = 0; home_remote_overlap_count <= std::min(blocker_home_count - home_home_overlap_count, blocked_remote_count); ++home_remote_overlap_count) {
                    for (int remote_remote_overlap_count = 0; remote_remote_overlap_count <= std::min(blocker_remote_count - remote_home_overlap_count, blocked_remote_count - home_remote_overlap_count); ++remote_remote_overlap_count) {

                        double p_scenario = GetOverlapProbability(total_region_count,
                            txn_blocker, txn_blocked,
                            home_home_overlap_count, home_remote_overlap_count, remote_home_overlap_count, remote_remote_overlap_count,
                            X_regions_matching);
                        if (p_scenario <= 0.0) continue;

                        total_p_scenario += p_scenario;

                        total_no_conflict_rw += p_scenario * utils::GetNoConflictProbabilityForNTransactions(p_hh.prob_rw, home_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_hr.prob_rw, home_remote_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rh.prob_rw, remote_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rr.prob_rw, remote_remote_overlap_count);

                        total_no_conflict_wr += p_scenario * utils::GetNoConflictProbabilityForNTransactions(p_hh.prob_wr, home_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_hr.prob_wr, home_remote_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rh.prob_wr, remote_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rr.prob_wr, remote_remote_overlap_count);

                        total_no_conflict_ww += p_scenario * utils::GetNoConflictProbabilityForNTransactions(p_hh.prob_ww, home_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_hr.prob_ww, home_remote_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rh.prob_ww, remote_home_overlap_count)
                                                    * utils::GetNoConflictProbabilityForNTransactions(p_rr.prob_ww, remote_remote_overlap_count);
                    }
                }
            }
        }

        assert(abs(total_p_scenario - 1.0) < 1e-6);

        return ConflictProbability(1.0 - total_no_conflict_rw, 1.0 - total_no_conflict_wr, 1.0 - total_no_conflict_ww);
    }

    double ConflictProbEvaluator::GetBinomial(int n, int k) {
        if (k < 0 || k > n || n < 0) {
            return 0.0;
        }
        return boost::math::binomial_coefficient<double>(n, k);
    }

    double ConflictProbEvaluator::GetOverlapProbability(int total_region_count, const TxnHomeRemoteRegionDataAccessPattern &txn_blocker,
                                                   const TxnHomeRemoteRegionDataAccessPattern &txn_blocked,
        int home_home_overlap_count, int home_remote_overlap_count,
        int remote_home_overlap_count, int remote_remote_overlap_count,
        std::optional<bool> X_regions_matching) {

        int blocker_home_count = txn_blocker.kHomeRegionCount;
        int blocker_remote_count = txn_blocker.kRemoteRegionCount;
        int blocked_home_count = txn_blocked.kHomeRegionCount;
        int blocked_remote_count = txn_blocked.kRemoteRegionCount;

        double matching_blocked_home_ways;
        double total_blocked_home_ways;

        if (txn_blocker.kHomeRegionIsRegionX && txn_blocked.kHomeRegionIsRegionX && X_regions_matching.has_value()) {
            if (X_regions_matching.value()) {
                matching_blocked_home_ways = (home_home_overlap_count == 1) ? 1.0 : 0.0;
                total_blocked_home_ways = 1.0;
            } else {
                if (home_home_overlap_count == 0) {
                    matching_blocked_home_ways = GetBinomial(blocker_remote_count, remote_home_overlap_count) *
                        GetBinomial(total_region_count - blocker_home_count - blocker_remote_count, blocked_home_count - remote_home_overlap_count);
                } else {
                    matching_blocked_home_ways = 0.0;
                }
                total_blocked_home_ways = GetBinomial(total_region_count - blocker_home_count, blocked_home_count);
            }
        }
        else {
            matching_blocked_home_ways = GetBinomial(blocker_home_count, home_home_overlap_count) *
                GetBinomial(blocker_remote_count, remote_home_overlap_count) *
                GetBinomial(total_region_count - blocker_home_count - blocker_remote_count, blocked_home_count - home_home_overlap_count - remote_home_overlap_count);
            total_blocked_home_ways =  GetBinomial(total_region_count, blocked_home_count);
        }

        double matching_blocked_remote_ways = GetBinomial(blocker_home_count - home_home_overlap_count, home_remote_overlap_count) *
            GetBinomial(blocker_remote_count - remote_home_overlap_count, remote_remote_overlap_count) *
            GetBinomial(total_region_count - blocker_home_count - blocker_remote_count - (blocked_home_count - home_home_overlap_count - remote_home_overlap_count)
                , blocked_remote_count - home_remote_overlap_count - remote_remote_overlap_count);

        double total_ways = total_blocked_home_ways * GetBinomial(total_region_count - blocked_home_count, blocked_remote_count);

        return matching_blocked_home_ways * matching_blocked_remote_ways / total_ways;
    }

    ConflictProbability ConflictProbEvaluator::GetPerTableToPerTable(const TxnPerTableDataAccessPattern &txn_blocker,
                                                                     const TxnPerTableDataAccessPattern &txn_blocked,
                                                                     const DBSize& db_size) {
        const auto* mt_db_size = dynamic_cast<const MultiTableDBSize*>(&db_size);
        if (mt_db_size == nullptr) {
            throw std::invalid_argument("Expected MultiTableDBSize when evaluating per-table access patterns");
        }

        double no_conflict_rw_matching_X = 1.0;
        double no_conflict_wr_matching_X = 1.0;
        double no_conflict_ww_matching_X = 1.0;
        double no_conflict_rw_nonmatching_X = 1.0;
        double no_conflict_wr_nonmatching_X = 1.0;
        double no_conflict_ww_nonmatching_X = 1.0;

        std::set<std::string> all_tables;
        for (const auto& pair : txn_blocker.patterns) {
            all_tables.insert(pair.first);
        }
        for (const auto& pair : txn_blocked.patterns) {
            all_tables.insert(pair.first);
        }

        double prob_of_matching_X = 1.0 / db_size.kRegionCount;

        for (const auto& table : all_tables) {
            std::shared_ptr<const AbstractTxnDataAccessPattern> blocker_pat;
            auto it_b = txn_blocker.patterns.find(table);
            if (it_b != txn_blocker.patterns.end()) {
                blocker_pat = it_b->second;
            }

            std::shared_ptr<const AbstractTxnDataAccessPattern> blocked_pat;
            auto it_a = txn_blocked.patterns.find(table);
            if (it_a != txn_blocked.patterns.end()) {
                blocked_pat = it_a->second;
            }

            if (!blocker_pat || !blocked_pat) {
                continue;
            }

            auto it_size = mt_db_size->table_sizes.find(table);
            if (it_size == mt_db_size->table_sizes.end() || !it_size->second) {
                throw std::invalid_argument("Table size not found for table: " + table);
            }
            const DBSize& table_db_size = *it_size->second;

            ConflictProbability cp_matching_X = Evaluate(*blocker_pat, *blocked_pat, table_db_size, true);
            no_conflict_rw_matching_X *= (1.0 - cp_matching_X.prob_rw);
            no_conflict_wr_matching_X *= (1.0 - cp_matching_X.prob_wr);
            no_conflict_ww_matching_X *= (1.0 - cp_matching_X.prob_ww);

            ConflictProbability cp_nonmatching_X = Evaluate(*blocker_pat, *blocked_pat, table_db_size, false);
            no_conflict_rw_nonmatching_X *= (1.0 - cp_nonmatching_X.prob_rw);
            no_conflict_wr_nonmatching_X *= (1.0 - cp_nonmatching_X.prob_wr);
            no_conflict_ww_nonmatching_X *= (1.0 - cp_nonmatching_X.prob_ww);
        }

        return ConflictProbability(
            prob_of_matching_X * (1.0 - no_conflict_rw_matching_X) + (1 - prob_of_matching_X) * (1 - no_conflict_rw_nonmatching_X),
            prob_of_matching_X * (1.0 - no_conflict_wr_matching_X) + (1 - prob_of_matching_X) * (1 - no_conflict_wr_nonmatching_X),
            prob_of_matching_X * (1.0 - no_conflict_ww_matching_X) + (1 - prob_of_matching_X) * (1 - no_conflict_ww_nonmatching_X)
        );
    }
}
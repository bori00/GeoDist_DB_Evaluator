#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "LockData.h"
#include "Transaction.h"

class ConcurrencyController {
public:
    uint32_t num_regions{0};
    double kWRTTMs{0.0};
    std::unordered_map<Key, LockData> lock_table;

    ConcurrencyController() = default;

    explicit ConcurrencyController(const Database& db, double wrtt_ms = 0.0)
        : num_regions(db.kNumRegions), kWRTTMs(wrtt_ms) {
        for (const auto& [table_name, table] : db.kTables) {
            for (uint32_t r = 0; r < db.kNumRegions; ++r) {
                for (uint32_t id = 0; id < table.kNumKeysPerRegion; ++id) {
                    Key k{table_name, r, id};
                    lock_table[k] = LockData{};
                }
            }
        }
    }

    void RequestRead_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        ReadSnapshot(txn, t_now_ms);
        RegisterReadAttempt(txn, t_now_ms, txn->home_region_id);
    }

    void RequestWrite_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        RegisterWriteAttempt(txn, t_now_ms, txn->home_region_id);
    }

    SunstormAbortMap RequestCommit_Local(const std::shared_ptr<Transaction>& txn) {
        SunstormAbortMap aborted_txns_map;

        aborted_txns_map = VerifyNoDangerousStructures(txn, txn->home_region_id);
        if (txn->status_known_to_region[txn->home_region_id] == TxnStatus::ABORTED) {
            return aborted_txns_map;
        }

        txn->status_known_to_region[txn->home_region_id] = TxnStatus::PREPARED;
        if (!txn->is_multi_region) {
            txn->status = TxnStatus::PREPARED;
        }
        return aborted_txns_map;
    }



    SunstormAbortMap RequestCommit_Remote(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        SunstormAbortMap aborted_txns_map;

        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r != txn->home_region_id) {
                RequestCommit_RemoteRegion(txn, r, t_now_ms, aborted_txns_map);
            }
        }

        bool all_prepared = true;
        for (uint32_t r = 0; r < num_regions; ++r) {
            if (txn->status_known_to_region[r] != TxnStatus::PREPARED) {
                all_prepared = false;
                break;
            }
        }

        if (all_prepared) {
            txn->status = TxnStatus::PREPARED;
        }

        return aborted_txns_map;
    }

    void Commit(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        if (txn->status != TxnStatus::PREPARED) {
            throw std::runtime_error("Cannot commit transaction that is not in PREPARED state");
        }

        for (const auto& key : txn->write_keys) {
            lock_table[key].last_write_timestamp = t_now_ms;
        }

        txn->status = TxnStatus::COMMITTED;
        for (size_t r = 0; r < txn->status_known_to_region.size(); ++r) {
            txn->status_known_to_region[r] = TxnStatus::COMMITTED;
        }
        releaseLocks(txn);
    }

    void Abort(const std::shared_ptr<Transaction>& txn) {
        txn->status = TxnStatus::ABORTED;
        for (size_t r = 0; r < txn->status_known_to_region.size(); ++r) {
            txn->status_known_to_region[r] = TxnStatus::ABORTED;
        }
        txn->clear_in_RW_conflicts();
        txn->clear_out_RW_conflicts();
        releaseLocks(txn);
    }

private:
    void releaseLocksInRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        for (const auto& key : txn->read_keys) {
            if (key.region == region_id) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) {
                    it->second.readers_local.erase(txn);
                }
            }
        }
        for (const auto& key : txn->write_keys) {
            if (key.region == region_id) {
                auto it = lock_table.find(key);
                if (it != lock_table.end()) {
                    it->second.writers_local.erase(txn);
                }
            }
        }
    }

    void releaseLocks(const std::shared_ptr<Transaction>& txn) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            releaseLocksInRegion(txn, r);
        }
    }

    void RequestCommit_RemoteRegion(const std::shared_ptr<Transaction>& txn,
                                   uint32_t region_id,
                                   double t_now_ms,
                                   SunstormAbortMap& aborted_txns_map) {
        RegisterReadAttempt(txn, t_now_ms, region_id);
        RegisterWriteAttempt(txn, t_now_ms, region_id);

        if (!VerifyValidAsyncSnapshotPerRegion(txn, region_id)) {
            abortTxnInRegion(txn, aborted_txns_map, region_id);
            return;
        }

        auto remote_aborts = VerifyNoDangerousStructures(txn, region_id);
        for (const auto& [ab_id, entry] : remote_aborts) {
            auto& merged = aborted_txns_map[ab_id];
            merged.txn = entry.txn;
            merged.regions.insert(entry.regions.begin(), entry.regions.end());
        }

        if (txn->status_known_to_region[region_id] != TxnStatus::ABORTED) {
            txn->status_known_to_region[region_id] = TxnStatus::PREPARED;
        }
    }

    void abortTxnInRegion(const std::shared_ptr<Transaction>& target_txn,
                          SunstormAbortMap& aborted_txns_map,
                          uint32_t region_id) {
        target_txn->status_known_to_region[region_id] = TxnStatus::ABORTED;
        releaseLocksInRegion(target_txn, region_id);
        auto& entry = aborted_txns_map[target_txn->txn_id];
        entry.txn = target_txn;
        entry.regions.insert(region_id);
    }

    bool VerifyValidAsyncSnapshotPerRegion(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        if (region_id == txn->home_region_id) {
            return true;
        }

        auto it_snap = txn->kRWSetRegionToSnapshot.find(region_id);
        if (it_snap == txn->kRWSetRegionToSnapshot.end()) {
            throw std::runtime_error("Snapshot timestamp not found in kRWSetRegionToSnapshot for region " + std::to_string(region_id));
        }
        double snapshot_time = it_snap->second;

        for (const auto& key : txn->read_keys) {
            if (key.region == region_id) {
                auto it_lock = lock_table.find(key);
                if (it_lock != lock_table.end() && it_lock->second.last_write_timestamp > snapshot_time) {
                    return false;
                }
            }
        }

        for (const auto& key : txn->write_keys) {
            if (key.region == region_id) {
                auto it_lock = lock_table.find(key);
                if (it_lock != lock_table.end() && it_lock->second.last_write_timestamp > snapshot_time) {
                    return false;
                }
            }
        }

        return true;
    }

    SunstormAbortMap VerifyNoDangerousStructures(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        SunstormAbortMap aborted_txns_map;
        if (txn->status_known_to_region[region_id] == TxnStatus::ABORTED) return aborted_txns_map;

        // Evaluate before applying: aborting as we scan made both the victim set
        // and the outcome depend on the traversal order of in_RW_conflicts,
        // which is a pointer-keyed set and so ordered by heap address.
        bool self_abort = false;
        std::vector<std::shared_ptr<Transaction>> victims;
        for (const auto& b : txn->in_RW_conflicts[region_id]) {
            if (b->status_known_to_region[region_id] == TxnStatus::ABORTED) continue;

            bool is_b_prep = (b->status_known_to_region[region_id] == TxnStatus::PREPARED);
            if ((txn->is_multi_region || b->is_multi_region) && is_b_prep) {
                self_abort = true;
                continue;
            }

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts[region_id]) {
                if (a != b && a->status_known_to_region[region_id] != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }

            if (chain_found) {
                if (is_b_prep || b->status_known_to_region[region_id] == TxnStatus::COMMITTED) {
                    self_abort = true;
                } else {
                    victims.push_back(b);
                }
            }
        }

        // txn aborting itself resolves the structures it is part of, so the
        // victims are left alone in that case.
        if (self_abort) {
            abortTxnInRegion(txn, aborted_txns_map, region_id);
            return aborted_txns_map;
        }

        // Apply in a fixed order: aborted_txns_map is an unordered_map, whose
        // iteration order depends on insertion sequence, and that order reaches
        // the event queue. txn_id alone is not unique (retries reuse it).
        std::sort(victims.begin(), victims.end(),
                  [](const std::shared_ptr<Transaction>& x, const std::shared_ptr<Transaction>& y) {
                      if (x->txn_id != y->txn_id) return x->txn_id < y->txn_id;
                      return x->attempt_count < y->attempt_count;
                  });
        for (const auto& b : victims) {
            abortTxnInRegion(b, aborted_txns_map, region_id);
        }

        for (const auto& d : txn->out_RW_conflicts[region_id]) {
            if (d->status_known_to_region[region_id] == TxnStatus::ABORTED) continue;

            bool is_d_prep = (d->status_known_to_region[region_id] == TxnStatus::PREPARED);
            bool is_d_comm = (d->status_known_to_region[region_id] == TxnStatus::COMMITTED);
            if ((txn->is_multi_region || d->is_multi_region) && (is_d_prep || is_d_comm)) {
                abortTxnInRegion(txn, aborted_txns_map, region_id);
                return aborted_txns_map;
            }
        }

        return aborted_txns_map;
    }

    void RegisterReadAttempt(const std::shared_ptr<Transaction>& txn, double t_now_ms, uint32_t region_id) {
        for (const auto& key : txn->read_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.readers_local.insert(txn);

            size_t total_writers = lock_data.writers_local.size();
            size_t inactive_writers = 0;

            for (const auto& writer : lock_data.writers_local) {
                bool is_active_or_prepared = (writer->status_known_to_region[key.region] == TxnStatus::ACTIVE ||
                                              writer->status_known_to_region[key.region] == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_writers++;
                } else if (writer != txn) {
                    writer->in_RW_conflicts[key.region].insert(txn);
                    txn->out_RW_conflicts[key.region].insert(writer);
                }
            }

            if (total_writers > 0 && (static_cast<double>(inactive_writers) / static_cast<double>(total_writers)) > 0.20) {
                lock_data.cleanupWritersLocal();
            }
        }
    }

    void RegisterWriteAttempt(const std::shared_ptr<Transaction>& txn, double t_now_ms, uint32_t region_id) {
        for (const auto& key : txn->write_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.writers_local.insert(txn);

            size_t total_readers = lock_data.readers_local.size();
            size_t inactive_readers = 0;

            for (const auto& reader : lock_data.readers_local) {
                bool is_active_or_prepared = (reader->status_known_to_region[key.region] == TxnStatus::ACTIVE ||
                                              reader->status_known_to_region[key.region] == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_readers++;
                } else if (reader != txn) {
                    txn->in_RW_conflicts[key.region].insert(reader);
                    reader->out_RW_conflicts[key.region].insert(txn);
                }
            }

            if (total_readers > 0 && (static_cast<double>(inactive_readers) / static_cast<double>(total_readers)) > 0.20) {
                lock_data.cleanupReadersLocal();
            }
        }
    }

    void ReadSnapshot(const std::shared_ptr<Transaction>& txn, double t_now_ms) {
        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r == txn->home_region_id) {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms;
            } else {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms - (kWRTTMs / 2.0);
            }
        }
    }
};

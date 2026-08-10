#pragma once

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
        if (!txn) return;

        ReadSnapshot(txn, t_now_ms);
        RegisterReadAttempt(txn, t_now_ms, txn->home_region_id);
    }

    void RequestWrite_Local(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        if (!txn) return;

        RegisterWriteAttempt(txn, t_now_ms, txn->home_region_id);
    }

    std::set<std::shared_ptr<Transaction>> RequestCommit_Local(const std::shared_ptr<Transaction>& txn) {
        std::set<std::shared_ptr<Transaction>> aborted_txns;
        if (!txn) return aborted_txns;
        if (txn->status == TxnStatus::ABORTED) {
            txn->is_aborted = true;
            return aborted_txns;
        }

        aborted_txns = VerifyNoDangerousStructures(txn, txn->home_region_id);
        if (txn->status == TxnStatus::ABORTED) {
            return aborted_txns;
        }

        txn->status = TxnStatus::PREPARED;
        txn->is_aborted = false;
        return aborted_txns;
    }

    std::set<std::shared_ptr<Transaction>> RequestCommit_Remote(const std::shared_ptr<Transaction>& txn, double t_now_ms = 0.0) {
        std::set<std::shared_ptr<Transaction>> aborted_txns;
        if (!txn) return aborted_txns;
        if (txn->status == TxnStatus::ABORTED) {
            txn->is_aborted = true;
            return aborted_txns;
        }

        if (!VerifyValidAsyncSnapshot(txn)) {
            txn->status = TxnStatus::ABORTED;
            txn->is_aborted = true;
            txn->clear_in_RW_conflicts();
            txn->clear_out_RW_conflicts();
            releaseLocks(txn);
            aborted_txns.insert(txn);
            return aborted_txns;
        }

        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r != txn->home_region_id) {
                RegisterReadAttempt(txn, t_now_ms, r);
                RegisterWriteAttempt(txn, t_now_ms, r);
            }
        }

        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r != txn->home_region_id) {
                auto remote_aborts = VerifyNoDangerousStructures(txn, r);
                aborted_txns.insert(remote_aborts.begin(), remote_aborts.end());
                if (txn->status == TxnStatus::ABORTED) {
                    return aborted_txns;
                }
            }
        }

        txn->status = TxnStatus::PREPARED;
        txn->is_aborted = false;
        return aborted_txns;
    }

    void releaseLocks(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;
        for (const auto& key : txn->read_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.readers_local.erase(txn);
            }
        }
        for (const auto& key : txn->write_keys) {
            auto it = lock_table.find(key);
            if (it != lock_table.end()) {
                it->second.writers_local.erase(txn);
            }
        }
    }

private:
    bool VerifyValidAsyncSnapshot(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return true;

        uint32_t home_region = txn->home_region_id;

        auto no_write_to_key_since_snapshot = [&](const Key& key) -> bool {
            if (key.region == home_region) {
                return true;
            }

            auto it_snap = txn->kRWSetRegionToSnapshot.find(key.region);
            if (it_snap == txn->kRWSetRegionToSnapshot.end()) {
                throw std::runtime_error("Snapshot timestamp not found in kRWSetRegionToSnapshot for region " + std::to_string(key.region));
            }
            double snapshot_time = it_snap->second;

            auto it_lock = lock_table.find(key);
            if (it_lock != lock_table.end()) {
                const auto& lock_data = it_lock->second;
                if (lock_data.last_write_timestamp > snapshot_time) {
                    return false;
                }
            }
            return true;
        };

        for (const auto& key : txn->read_keys) {
            if (!no_write_to_key_since_snapshot(key)) return false;
        }

        for (const auto& key : txn->write_keys) {
            if (!no_write_to_key_since_snapshot(key)) return false;
        }

        return true;
    }

    std::set<std::shared_ptr<Transaction>> VerifyNoDangerousStructures(const std::shared_ptr<Transaction>& txn, uint32_t region_id) {
        std::set<std::shared_ptr<Transaction>> aborted_txns;
        if (!txn) return aborted_txns;

        for (const auto& b : txn->in_RW_conflicts[region_id]) {
            if (!b || b->status == TxnStatus::ABORTED || b->status == TxnStatus::COMMITTED) continue;

            if ((txn->is_multi_region || b->is_multi_region) && b->status == TxnStatus::PREPARED) {
                txn->status = TxnStatus::ABORTED;
                txn->is_aborted = true;
                txn->clear_in_RW_conflicts();
                txn->clear_out_RW_conflicts();
                releaseLocks(txn);
                aborted_txns.insert(txn);
                return aborted_txns;
            }

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts[region_id]) {
                if (a && a != b && a->status != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }

            if (chain_found) {
                if (b->status == TxnStatus::PREPARED) {
                    txn->status = TxnStatus::ABORTED;
                    txn->is_aborted = true;
                    txn->clear_in_RW_conflicts();
                    txn->clear_out_RW_conflicts();
                    releaseLocks(txn);
                    aborted_txns.insert(txn);
                    return aborted_txns;
                } else {
                    b->status = TxnStatus::ABORTED;
                    b->is_aborted = true;
                    b->clear_in_RW_conflicts();
                    b->clear_out_RW_conflicts();
                    releaseLocks(b);
                    aborted_txns.insert(b);
                }
            }
        }

        for (const auto& d : txn->out_RW_conflicts[region_id]) {
            if (!d || d->status == TxnStatus::ABORTED) continue;

            if ((txn->is_multi_region || d->is_multi_region) &&
                (d->status == TxnStatus::PREPARED || d->status == TxnStatus::COMMITTED)) {
                txn->status = TxnStatus::ABORTED;
                txn->is_aborted = true;
                txn->clear_in_RW_conflicts();
                txn->clear_out_RW_conflicts();
                releaseLocks(txn);
                aborted_txns.insert(txn);
                return aborted_txns;
            }
        }

        return aborted_txns;
    }

    void RegisterReadAttempt(const std::shared_ptr<Transaction>& txn, double t_now_ms, uint32_t region_id) {
        if (!txn) return;

        for (const auto& key : txn->read_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.readers_local.insert(txn);

            size_t total_writers = lock_data.writers_local.size();
            size_t inactive_writers = 0;

            for (const auto& writer : lock_data.writers_local) {
                bool is_active_or_prepared = writer && (writer->status == TxnStatus::ACTIVE || writer->status == TxnStatus::PREPARED);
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
        if (!txn) return;

        for (const auto& key : txn->write_keys) {
            if (key.region != region_id) {
                continue;
            }

            auto& lock_data = lock_table[key];

            lock_data.writers_local.insert(txn);

            size_t total_readers = lock_data.readers_local.size();
            size_t inactive_readers = 0;

            for (const auto& reader : lock_data.readers_local) {
                bool is_active_or_prepared = reader && (reader->status == TxnStatus::ACTIVE || reader->status == TxnStatus::PREPARED);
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
        if (!txn) return;
        for (uint32_t r = 0; r < num_regions; ++r) {
            if (r == txn->home_region_id) {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms;
            } else {
                txn->kRWSetRegionToSnapshot[r] = t_now_ms - (kWRTTMs / 2.0);
            }
        }
    }
};

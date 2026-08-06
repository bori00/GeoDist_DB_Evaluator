#pragma once

#include <algorithm>
#include <map>
#include <memory>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "SSILockData.h"
#include "Transaction.h"

class SSIManager {
public:
    std::map<Key, SSILockData> lock_table;

    SSIManager() = default;

    explicit SSIManager(const Database& db) {
        for (const auto& [table_name, table] : db.kTables) {
            for (uint32_t r = 0; r < db.kNumRegions; ++r) {
                for (uint32_t id = 0; id < table.kNumKeysPerRegion; ++id) {
                    Key k{table_name, r, id};
                    lock_table[k] = SSILockData{};
                }
            }
        }
    }

    void readRequest(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;

        for (const auto& key : txn->read_keys) {
            auto& lock_data = lock_table[key];

            if (std::find(lock_data.readers.begin(), lock_data.readers.end(), txn) == lock_data.readers.end()) {
                lock_data.readers.push_back(txn);
            }

            for (const auto& writer : lock_data.writers) {
                if (writer && writer != txn && writer->status == TxnStatus::ACTIVE) {
                    if (std::find(writer->in_RW_conflicts.begin(), writer->in_RW_conflicts.end(), txn) == writer->in_RW_conflicts.end()) {
                        writer->in_RW_conflicts.push_back(txn);
                    }
                    if (std::find(txn->out_RW_conflicts.begin(), txn->out_RW_conflicts.end(), writer) == txn->out_RW_conflicts.end()) {
                        txn->out_RW_conflicts.push_back(writer);
                    }
                }
            }
        }
    }

    void writeRequest(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return;

        for (const auto& key : txn->write_keys) {
            auto& lock_data = lock_table[key];

            if (std::find(lock_data.writers.begin(), lock_data.writers.end(), txn) == lock_data.writers.end()) {
                lock_data.writers.push_back(txn);
            }

            for (const auto& reader : lock_data.readers) {
                if (reader && reader != txn && reader->status == TxnStatus::ACTIVE) {
                    if (std::find(txn->in_RW_conflicts.begin(), txn->in_RW_conflicts.end(), reader) == txn->in_RW_conflicts.end()) {
                        txn->in_RW_conflicts.push_back(reader);
                    }
                    if (std::find(reader->out_RW_conflicts.begin(), reader->out_RW_conflicts.end(), txn) == reader->out_RW_conflicts.end()) {
                        reader->out_RW_conflicts.push_back(txn);
                    }
                }
            }
        }
    }

    bool commitRequest(const std::shared_ptr<Transaction>& txn) {
        if (!txn) return false;
        if (txn->status == TxnStatus::ABORTED) {
            txn->is_aborted = true;
            return false;
        }

        for (const auto& b : txn->in_RW_conflicts) {
            if (!b || b->status == TxnStatus::ABORTED) continue;

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts) {
                if (a && a != b && a != txn && a->status != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }

            if (chain_found) {
                b->status = TxnStatus::ABORTED;
                b->is_aborted = true;
            }
        }

        txn->status = TxnStatus::COMMITTED;
        txn->is_aborted = false;
        return true;
    }
};

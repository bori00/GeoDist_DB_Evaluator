#pragma once

#include <algorithm>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>
#include "Database.h"
#include "Key.h"
#include "SSILockData.h"
#include "Transaction.h"

class SSIManager {
public:
    std::unordered_map<Key, SSILockData> lock_table;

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

            size_t total_writers = lock_data.writers.size();
            size_t inactive_writers = 0;

            for (const auto& writer : lock_data.writers) {
                bool is_active_or_prepared = writer && (writer->status == TxnStatus::ACTIVE || writer->status == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_writers++;
                } else if (writer != txn) {
                    if (std::find(writer->in_RW_conflicts.begin(), writer->in_RW_conflicts.end(), txn) == writer->in_RW_conflicts.end()) {
                        writer->in_RW_conflicts.push_back(txn);
                    }
                    if (std::find(txn->out_RW_conflicts.begin(), txn->out_RW_conflicts.end(), writer) == txn->out_RW_conflicts.end()) {
                        txn->out_RW_conflicts.push_back(writer);
                    }
                }
            }

            if (total_writers > 0 && (static_cast<double>(inactive_writers) / static_cast<double>(total_writers)) > 0.20) {
                lock_data.cleanupWriters();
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

            size_t total_readers = lock_data.readers.size();
            size_t inactive_readers = 0;

            for (const auto& reader : lock_data.readers) {
                bool is_active_or_prepared = reader && (reader->status == TxnStatus::ACTIVE || reader->status == TxnStatus::PREPARED);
                if (!is_active_or_prepared) {
                    inactive_readers++;
                } else if (reader != txn) {
                    if (std::find(txn->in_RW_conflicts.begin(), txn->in_RW_conflicts.end(), reader) == txn->in_RW_conflicts.end()) {
                        txn->in_RW_conflicts.push_back(reader);
                    }
                    if (std::find(reader->out_RW_conflicts.begin(), reader->out_RW_conflicts.end(), txn) == reader->out_RW_conflicts.end()) {
                        reader->out_RW_conflicts.push_back(txn);
                    }
                }
            }

            if (total_readers > 0 && (static_cast<double>(inactive_readers) / static_cast<double>(total_readers)) > 0.20) {
                lock_data.cleanupReaders();
            }
        }
    }

    std::set<std::shared_ptr<Transaction>> commitRequest(const std::shared_ptr<Transaction>& txn) {
        std::set<std::shared_ptr<Transaction>> aborted_txns;
        if (!txn) return aborted_txns;
        if (txn->status == TxnStatus::ABORTED) {
            txn->is_aborted = true;
            return aborted_txns;
        }

        for (const auto& b : txn->in_RW_conflicts) {
            if (!b || b->status == TxnStatus::ABORTED || b->status == TxnStatus::COMMITTED) continue;

            bool chain_found = false;
            for (const auto& a : b->in_RW_conflicts) {
                if (a && a != b && a->status != TxnStatus::ABORTED) {
                    chain_found = true;
                    break;
                }
            }

            if (chain_found) {
                if (b->status == TxnStatus::PREPARED) {
                    txn->status = TxnStatus::ABORTED;
                    txn->is_aborted = true;
                    aborted_txns.insert(txn);
                    return aborted_txns;
                } else {
                    b->status = TxnStatus::ABORTED;
                    b->is_aborted = true;
                    aborted_txns.insert(b);
                }
            }
        }

        txn->status = TxnStatus::PREPARED;
        txn->is_aborted = false;
        return aborted_txns;
    }
};

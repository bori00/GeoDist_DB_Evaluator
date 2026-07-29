#include <iostream>
#include <memory>
#include <vector>
#include "TxnCategory.h"
#include "Database.h"
#include "Table.h"
#include "LockingSystem.h"
#include "LocksOfKey.h"
#include "TxnTableDataAccessPattern.h"
#include "Workload.h"

std::string StateToString(LockState state) {
    switch (state) {
        case LockState::None: return "None";
        case LockState::Read: return "Read";
        case LockState::Write: return "Write";
    }
    return "Unknown";
}

int main(int argc, char* argv[]) {
    Table user_table(1000);
    Database db(3, {{"users", user_table}});
    LockingSystem locking_system(db);

    Key key1{"users", 0, 42};

    // Test Case 1: Younger writer aborted by older request
    std::cout << "--- Test Case 1: Younger writer aborted by older request ---" << std::endl;
    auto writer_younger = std::make_shared<Transaction>(103, TxnCategory(5.0, 15.0), std::vector<Key>{}, std::vector<Key>{key1}, 200.0);
    auto txn_older1 = std::make_shared<Transaction>(100, TxnCategory(5.0, 15.0), std::vector<Key>{}, std::vector<Key>{key1}, 50.0);

    locking_system.RequestLock(writer_younger, key1, true);
    std::cout << "Writer 103 (timestamp 200.0) current writer ID: " << locking_system.GetLocksOfKey(key1).current_writer->txn_id << std::endl;

    auto res1 = locking_system.RequestLock(txn_older1, key1, true);
    std::cout << "Aborted txns count: " << res1.aborted_txns.size() << std::endl;
    if (!res1.aborted_txns.empty()) {
        std::cout << "  Aborted Txn ID: " << res1.aborted_txns[0]->txn_id
                  << " (is_aborted: " << (res1.aborted_txns[0]->is_aborted ? "YES" : "NO") << ")" << std::endl;
    }
    std::cout << "New writer ID: " << locking_system.GetLocksOfKey(key1).current_writer->txn_id << std::endl;

    locking_system.ReleaseLocks(txn_older1);

    // Test Case 2: Younger readers aborted by older request
    std::cout << "\n--- Test Case 2: Younger readers aborted by older request ---" << std::endl;
    auto reader1_younger = std::make_shared<Transaction>(201, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 180.0);
    auto reader2_younger = std::make_shared<Transaction>(202, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 220.0);
    auto txn_older2 = std::make_shared<Transaction>(200, TxnCategory(5.0, 15.0), std::vector<Key>{}, std::vector<Key>{key1}, 30.0);

    locking_system.RequestLock(reader1_younger, key1, false);
    locking_system.RequestLock(reader2_younger, key1, false);
    std::cout << "Current active readers count: " << locking_system.GetLocksOfKey(key1).current_readers.size() << std::endl;

    auto res2 = locking_system.RequestLock(txn_older2, key1, true);
    std::cout << "Aborted readers count: " << res2.aborted_txns.size() << std::endl;
    for (const auto& ab : res2.aborted_txns) {
        std::cout << "  Aborted Reader ID: " << ab->txn_id
                  << " (is_aborted: " << (ab->is_aborted ? "YES" : "NO") << ")" << std::endl;
    }
    std::cout << "Txn 200 granted Write lock: " << (!res2.write_ready_txns.empty() ? "YES" : "NO") << std::endl;
    std::cout << "Lock state now: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    return 0;
}

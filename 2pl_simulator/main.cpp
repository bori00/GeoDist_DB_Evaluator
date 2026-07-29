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
    Table order_table(5000);

    Database db(3, {
        {"users", user_table},
        {"orders", order_table}
    });

    LockingSystem locking_system(db);

    Key key1{"users", 0, 42};

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{});
    auto txn2 = std::make_shared<Transaction>(102, TxnCategory(10.0, 20.0), std::vector<Key>{}, std::vector<Key>{key1});

    // Txn 101 requests Read Lock
    locking_system.RequestLock(txn1, key1, false);
    // Txn 102 requests Write Lock
    locking_system.RequestLock(txn2, key1, true);

    std::cout << "Updated keys count before GrantLocksWherePossible: " << locking_system.updated_keys.size() << std::endl;
    std::cout << "Lock state before grant: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // Grant locks where possible
    auto granted_txns = locking_system.GrantLocksWherePossible();
    std::cout << "\nGranted locks count: " << granted_txns.size() << std::endl;
    std::cout << "  Granted Txn ID: " << (granted_txns.empty() ? 0 : granted_txns[0]->txn_id) << std::endl;
    std::cout << "Lock state after grant: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // Release locks for Txn 101
    std::cout << "\nReleasing locks for Txn 101..." << std::endl;
    locking_system.ReleaseLocks(txn1);
    std::cout << "Lock state immediately after release (not granted to anyone yet): " << StateToString(locking_system.GetLockState(key1)) << std::endl;
    std::cout << "Updated keys count: " << locking_system.updated_keys.size() << std::endl;

    // Grant locks where possible again
    granted_txns = locking_system.GrantLocksWherePossible();
    std::cout << "\nGranted locks count after second GrantLocksWherePossible: " << granted_txns.size() << std::endl;
    std::cout << "  Granted Txn ID: " << (granted_txns.empty() ? 0 : granted_txns[0]->txn_id) << std::endl;
    std::cout << "Lock state after grant: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    return 0;
}

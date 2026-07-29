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

    std::cout << "Initial lock state: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{});
    auto txn2 = std::make_shared<Transaction>(102, TxnCategory(10.0, 20.0), std::vector<Key>{}, std::vector<Key>{key1});

    // Txn 1 requests Read Lock
    bool granted1 = locking_system.RequestLock(txn1, key1, false);
    std::cout << "Txn 101 Read Lock granted: " << (granted1 ? "YES" : "NO") << std::endl;
    std::cout << "Lock state: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // Txn 2 requests Write Lock (queued)
    bool granted2 = locking_system.RequestLock(txn2, key1, true);
    std::cout << "Txn 102 Write Lock granted: " << (granted2 ? "YES" : "NO") << std::endl;
    std::cout << "Lock state while Txn 101 holds Read and Txn 102 waits for Write: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    const auto& key_locks = locking_system.GetLocksOfKey(key1);
    std::cout << "  Read set size: " << key_locks.waiting_for_read_set.size() << std::endl;
    std::cout << "  Write queue length: " << key_locks.waiting_for_write_queue.size() << std::endl;

    // Txn 1 releases Read Lock
    locking_system.ReleaseLocks(txn1);
    std::cout << "\nLock state after Txn 101 releases Read Lock: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // Txn 2 releases Write Lock
    locking_system.ReleaseLocks(txn2);
    std::cout << "Lock state after Txn 102 releases Write Lock: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    return 0;
}

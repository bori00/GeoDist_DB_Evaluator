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

    // Create transactions with different start_timestamps
    auto reader1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 100.0);
    auto reader2 = std::make_shared<Transaction>(102, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 105.0);
    auto writer1 = std::make_shared<Transaction>(103, TxnCategory(5.0, 15.0), std::vector<Key>{}, std::vector<Key>{key1}, 110.0);
    auto reader3 = std::make_shared<Transaction>(104, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 120.0);

    // 1. Request read lock for reader1 -> should be granted immediately (top is Read)
    auto [r1_read, r1_write] = locking_system.RequestLock(reader1, key1, false);
    std::cout << "Reader 101 granted: " << (!r1_read.empty() ? "YES" : "NO") << std::endl;
    std::cout << "Lock state: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // 2. Request write lock for writer1 -> should be queued because lock is held for Read
    auto [w1_read, w1_write] = locking_system.RequestLock(writer1, key1, true);
    std::cout << "Writer 103 granted: " << (!w1_write.empty() ? "YES" : "NO") << std::endl;
    std::cout << "Waiting writers count: " << locking_system.GetLocksOfKey(key1).num_waiting_writers << std::endl;

    // 3. Request read lock for reader3 while lock is held for Read AND writer1 is waiting
    //    -> should NOT be granted immediately because num_waiting_writers > 0!
    auto [r3_read, r3_write] = locking_system.RequestLock(reader3, key1, false);
    std::cout << "Reader 104 granted immediately while writer waiting: " << (!r3_read.empty() ? "YES" : "NO") << std::endl;
    std::cout << "PQ size: " << locking_system.GetLocksOfKey(key1).waiting_queue.size() << std::endl;
    std::cout << "Top of PQ is Txn: " << locking_system.GetLocksOfKey(key1).waiting_queue.top().txn->txn_id << " (type: "
              << (locking_system.GetLocksOfKey(key1).waiting_queue.top().type == LockAccessType::Write ? "Write" : "Read") << ")" << std::endl;

    // 4. Release reader1 -> lock becomes None -> GrantLocksWherePossible grants write lock to top of PQ (writer1)
    std::cout << "\nReleasing Reader 101..." << std::endl;
    auto [rel_read, rel_write] = locking_system.ReleaseLocks(reader1);
    std::cout << "Newly ready write txns count: " << rel_write.size() << std::endl;
    if (!rel_write.empty()) {
        std::cout << "  Granted Write lock to Txn: " << rel_write[0]->txn_id << std::endl;
    }
    std::cout << "Lock state now: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    // 5. Release writer1 -> lock becomes None -> GrantLocksWherePossible grants read lock to reader3
    std::cout << "\nReleasing Writer 103..." << std::endl;
    auto [rel_read2, rel_write2] = locking_system.ReleaseLocks(writer1);
    std::cout << "Newly ready read txns count: " << rel_read2.size() << std::endl;
    if (!rel_read2.empty()) {
        std::cout << "  Granted Read lock to Txn: " << rel_read2[0]->txn_id << std::endl;
    }
    std::cout << "Lock state now: " << StateToString(locking_system.GetLockState(key1)) << std::endl;

    return 0;
}

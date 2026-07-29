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

int main(int argc, char* argv[]) {
    Table user_table(1000);
    Table order_table(5000);

    Database db(3, {
        {"users", user_table},
        {"orders", order_table}
    });

    LockingSystem locking_system(db);

    Key key1{"users", 0, 42};

    // txn1 requested earlier in physical time, but has later start_timestamp = 200.0
    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{}, std::vector<Key>{key1}, 200.0);
    // txn2 requested later in physical time, but has earlier start_timestamp = 100.0
    auto txn2 = std::make_shared<Transaction>(102, TxnCategory(10.0, 20.0), std::vector<Key>{}, std::vector<Key>{key1}, 100.0);

    // Push txn1 first, then txn2
    locking_system.RequestLock(txn1, key1, true);
    locking_system.RequestLock(txn2, key1, true);

    const auto& key_locks = locking_system.GetLocksOfKey(key1);
    std::cout << "Priority Queue size for write lock: " << key_locks.waiting_for_write_queue.size() << std::endl;
    std::cout << "Top Transaction ID (should be Txn 102 with timestamp 100.0): "
              << key_locks.waiting_for_write_queue.top()->txn_id
              << " (start_timestamp: " << key_locks.waiting_for_write_queue.top()->start_timestamp << ")" << std::endl;

    return 0;
}

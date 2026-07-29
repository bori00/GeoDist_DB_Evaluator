#include <iostream>
#include <memory>
#include <vector>
#include "TxnCategory.h"
#include "Database.h"
#include "Table.h"
#include "LockingSystem.h"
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
    Key key2{"orders", 1, 100};

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{key2});
    auto txn2 = std::make_shared<Transaction>(102, TxnCategory(10.0, 20.0), std::vector<Key>{key1}, std::vector<Key>{});

    // Both request lock on key1
    locking_system.RequestLock(txn1, key1);
    locking_system.RequestLock(txn1, key2);
    locking_system.RequestLock(txn2, key1);

    std::cout << "Initial Queue Length for (users, 0, 42): "
              << locking_system.waiting_queues["users"][0][42].size() << std::endl;
    std::cout << "Front Txn ID: " << locking_system.waiting_queues["users"][0][42].front()->txn_id << std::endl;

    // Release locks for txn1
    std::cout << "\nReleasing locks for Txn 101..." << std::endl;
    locking_system.ReleaseLocks(txn1);

    std::cout << "Queue Length after release: "
              << locking_system.waiting_queues["users"][0][42].size() << std::endl;
    std::cout << "New Front Txn ID: " << locking_system.waiting_queues["users"][0][42].front()->txn_id << std::endl;

    return 0;
}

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
    Key key2{"orders", 1, 100};

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{});
    auto txn2 = std::make_shared<Transaction>(102, TxnCategory(10.0, 20.0), std::vector<Key>{}, std::vector<Key>{key1});

    // Request Read lock on key1 for txn1
    auto [read_ready1, write_ready1] = locking_system.RequestLock(txn1, key1, false);
    std::cout << "Txn 101 RequestLock ready count: read=" << read_ready1.size() << ", write=" << write_ready1.size() << std::endl;
    if (!read_ready1.empty()) {
        std::cout << "  Txn " << read_ready1[0]->txn_id << " acquired all locks!" << std::endl;
    }

    // Request Write lock on key1 for txn2
    auto [read_ready2, write_ready2] = locking_system.RequestLock(txn2, key1, true);
    std::cout << "Txn 102 RequestLock ready count: read=" << read_ready2.size() << ", write=" << write_ready2.size() << std::endl;

    // Release locks for Txn 101
    std::cout << "\nReleasing locks for Txn 101..." << std::endl;
    locking_system.ReleaseLocks(txn1);

    // Call GrantLocksWherePossibleUpdatedKeys
    auto [read_updated, write_updated] = locking_system.GrantLocksWherePossibleUpdatedKeys();
    std::cout << "GrantLocksWherePossibleUpdatedKeys ready count: read=" << read_updated.size() << ", write=" << write_updated.size() << std::endl;
    if (!write_updated.empty()) {
        std::cout << "  Txn " << write_updated[0]->txn_id << " acquired all locks!" << std::endl;
    }

    return 0;
}

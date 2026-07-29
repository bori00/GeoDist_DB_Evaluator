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

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{key2});

    std::cout << "Txn 101 initial counts to acquire:" << std::endl;
    std::cout << "  Read keys to acquire: " << txn1->read_keys_to_acquire_count_ << std::endl;
    std::cout << "  Write keys to acquire: " << txn1->write_keys_to_acquire_count_ << std::endl;

    // Request Read lock on key1 and Write lock on key2
    locking_system.RequestLock(txn1, key1, false);
    locking_system.RequestLock(txn1, key2, true);

    // Grant locks
    locking_system.GrantLocksWherePossible();

    std::cout << "\nTxn 101 counts to acquire after GrantLocksWherePossible:" << std::endl;
    std::cout << "  Read keys to acquire: " << txn1->read_keys_to_acquire_count_ << std::endl;
    std::cout << "  Write keys to acquire: " << txn1->write_keys_to_acquire_count_ << std::endl;

    return 0;
}

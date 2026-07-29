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
    Key key2{"users", 0, 42};

    TxnId txn1 = 101;
    TxnId txn2 = 102;

    bool granted1 = locking_system.RequestLock(txn1, key1);
    bool granted2 = locking_system.RequestLock(txn2, key2);

    std::cout << "Requesting lock on " << key1.table_name << ", region " << key1.region << ", key " << key1.key_id << ":" << std::endl;
    std::cout << "  Txn " << txn1 << " lock granted immediately: " << (granted1 ? "YES" : "NO") << std::endl;
    std::cout << "  Txn " << txn2 << " lock granted immediately: " << (granted2 ? "YES" : "NO") << std::endl;

    auto& q = locking_system.waiting_queues["users"][0][42];
    std::cout << "  Queue length for key: " << q.size() << std::endl;

    return 0;
}

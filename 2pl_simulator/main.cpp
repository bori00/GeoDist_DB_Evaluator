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

    auto txn1 = std::make_shared<Transaction>(101, TxnCategory(5.0, 15.0), std::vector<Key>{key1}, std::vector<Key>{}, 100.5);

    std::cout << "Txn 101 initial state:" << std::endl;
    std::cout << "  Start timestamp: " << txn1->start_timestamp << std::endl;
    std::cout << "  End timestamp has value: " << (txn1->end_timestamp.has_value() ? "YES" : "NO") << std::endl;
    std::cout << "  Is aborted: " << (txn1->is_aborted ? "YES" : "NO") << std::endl;

    // Mutate end_timestamp and is_aborted on const reference/pointer
    txn1->end_timestamp = 125.0;
    txn1->is_aborted = true;

    std::cout << "\nTxn 101 updated state:" << std::endl;
    std::cout << "  Start timestamp: " << txn1->start_timestamp << std::endl;
    std::cout << "  End timestamp: " << txn1->end_timestamp.value() << std::endl;
    std::cout << "  Is aborted: " << (txn1->is_aborted ? "YES" : "NO") << std::endl;

    return 0;
}

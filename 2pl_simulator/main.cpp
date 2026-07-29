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

    auto global_user_pattern = std::make_shared<GlobalTxnTableDataAccessPattern>("users", 2, 1);
    TxnCategory cat_read_heavy(5.0, 15.0, {global_user_pattern});

    std::map<uint32_t, RegionAccessPattern> order_region_patterns = {
        {0, RegionAccessPattern(3, 1)},
        {1, RegionAccessPattern(2, 0)}
    };
    auto regional_order_pattern = std::make_shared<RegionalTxnTableDataAccessPattern>("orders", order_region_patterns);
    TxnCategory cat_write_heavy(10.0, 30.0, {regional_order_pattern});

    Workload workload(100.0, {
        {cat_read_heavy, 0.8},
        {cat_write_heavy, 0.2}
    }, db, 42); // fixed seed for reproducible test

    std::cout << "2PL Simulator initialized." << std::endl;
    std::cout << "Target throughput: " << workload.kTxnPerSecond << " txn/s" << std::endl;

    std::cout << "\nGenerating 5 sample transactions from Workload:" << std::endl;
    for (int i = 1; i <= 5; ++i) {
        Transaction txn = workload.GetNextTxn();
        std::cout << "Txn #" << i << ":" << std::endl;
        std::cout << "  Read Keys (" << txn.read_keys.size() << "):" << std::endl;
        for (const auto& k : txn.read_keys) {
            std::cout << "    Table=" << k.table_name << ", Region=" << k.region << ", KeyID=" << k.key_id << std::endl;
        }
        std::cout << "  Write Keys (" << txn.write_keys.size() << "):" << std::endl;
        for (const auto& k : txn.write_keys) {
            std::cout << "    Table=" << k.table_name << ", Region=" << k.region << ", KeyID=" << k.key_id << std::endl;
        }
    }

    return 0;
}

#include <iostream>
#include <memory>
#include <vector>
#include "TxnCategory.h"
#include "Database.h"
#include "Table.h"
#include "LockingSystem.h"
#include "TxnTableDataAccessPattern.h"

int main(int argc, char* argv[]) {
    Table user_table(1000);
    Table order_table(5000);

    Database db(3, {
        {"users", user_table},
        {"orders", order_table}
    });

    LockingSystem locking_system(db);

    auto global_user_pattern = std::make_shared<GlobalTxnTableDataAccessPattern>("users", 5, 2);

    std::map<uint32_t, RegionAccessPattern> order_region_patterns = {
        {0, RegionAccessPattern(10, 2)},
        {1, RegionAccessPattern(5, 0)},
        {2, RegionAccessPattern(0, 1)}
    };
    auto regional_order_pattern = std::make_shared<RegionalTxnTableDataAccessPattern>("orders", order_region_patterns);

    TxnCategory category(10.5, 25.0, {global_user_pattern, regional_order_pattern});

    std::cout << "2PL Simulator initialized." << std::endl;
    std::cout << "Read-only locks latency: " << category.read_only_locks_latency_ms << " ms" << std::endl;
    std::cout << "Read-write locks latency: " << category.read_write_locks_latency_ms << " ms" << std::endl;
    std::cout << "Number of access patterns in category: " << category.table_data_access_patterns.size() << std::endl;

    for (const auto& pattern : category.table_data_access_patterns) {
        if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pattern)) {
            std::cout << "  [Global] Table: " << global->kTableName
                      << ", Reads: " << global->kNumKeysToRead
                      << ", Writes: " << global->kNumKeysToWrite << std::endl;
        } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pattern)) {
            std::cout << "  [Regional] Table: " << regional->kTableName << std::endl;
            for (const auto& [region_id, access] : regional->kRegionAccessPatterns) {
                std::cout << "    Region " << region_id
                          << " -> Reads: " << access.kNumKeysToRead
                          << ", Writes: " << access.kNumKeysToWrite << std::endl;
            }
        }
    }

    return 0;
}

#include <iostream>
#include "TxnCategory.h"
#include "Database.h"
#include "Table.h"

int main(int argc, char* argv[]) {
    TxnCategory category(10.5, 25.0);

    Table user_table(1000);
    Table order_table(5000);

    Database db(3, {
        {"users", user_table},
        {"orders", order_table}
    });

    std::cout << "2PL Simulator initialized." << std::endl;
    std::cout << "Read-only locks latency: " << category.read_only_locks_latency_ms << " ms" << std::endl;
    std::cout << "Read-write locks latency: " << category.read_write_locks_latency_ms << " ms" << std::endl;
    std::cout << "Database regions: " << db.kNumRegions << std::endl;
    for (const auto& [name, table] : db.kTables) {
        std::cout << "  Table '" << name << "' keys per region: " << table.kNumKeysPerRegion << std::endl;
    }
    return 0;
}

#include <iostream>
#include <memory>
#include <vector>
#include "Database.h"
#include "Simulator.h"
#include "Table.h"
#include "TxnCategory.h"
#include "TxnTableDataAccessPattern.h"
#include "Workload.h"

int main(int argc, char* argv[]) {
    // 1 table with 10 keys per region to force high lock contention
    Table user_table(10);
    Database db(1, {{"users", user_table}});

    // 10ms read latency, 20ms write latency
    auto pattern = std::make_shared<GlobalTxnTableDataAccessPattern>("users", 3, 2);
    TxnCategory cat(10.0, 20.0, {pattern});

    // High contention workload: 200 txns per second
    Workload workload(200.0, {{cat, 1.0}}, db, 12345);

    Simulator simulator(workload);

    std::cout << "Starting high-contention simulation for 1000 ms (200 txns/sec)..." << std::endl;
    simulator.RunFor(1000.0);

    std::cout << "\nSimulation Summary:" << std::endl;
    std::cout << "  Current simulation time: " << simulator.GetCurrentTime() << " ms" << std::endl;
    std::cout << "  Total transactions generated: " << simulator.GetTransactions().size() << std::endl;

    size_t completed = 0;
    size_t aborted = 0;
    size_t in_flight = 0;

    for (const auto& txn : simulator.GetTransactions()) {
        if (txn->is_aborted) {
            aborted++;
        } else if (txn->end_timestamp.has_value()) {
            completed++;
        } else {
            in_flight++;
        }
    }

    std::cout << "  Completed transactions: " << completed << std::endl;
    std::cout << "  Aborted transactions: " << aborted << std::endl;
    std::cout << "  In-flight transactions: " << in_flight << std::endl;

    std::cout << "\nSample transaction statuses:" << std::endl;
    size_t count = 0;
    for (const auto& txn : simulator.GetTransactions()) {
        std::cout << "  Txn " << txn->txn_id << " (start: " << txn->start_timestamp << " ms, end: ";
        if (txn->end_timestamp.has_value()) {
            std::cout << txn->end_timestamp.value() << " ms";
        } else {
            std::cout << "N/A";
        }
        std::cout << ", aborted: " << (txn->is_aborted ? "YES" : "NO") << ")" << std::endl;
        if (++count >= 10) break;
    }

    return 0;
}

#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include "Simulator.h"
#include "Workload.h"

int main(int argc, char* argv[]) {
    std::string json_filepath = "../2pl_simulator/sample_workload.json";
    if (argc > 1) {
        json_filepath = argv[1];
    }

    std::cout << "Loading workload from JSON file: " << json_filepath << std::endl;

    Workload workload = Workload::LoadFromJsonFile(json_filepath);

    std::cout << "Workload configuration:" << std::endl;
    std::cout << "  Txn per second: " << workload.kTxnPerSecond << std::endl;
    std::cout << "  Simulation duration: " << workload.simulation_duration_ms << " ms" << std::endl;
    std::cout << "  Database regions: " << workload.db.kNumRegions << std::endl;
    std::cout << "  Database tables: " << workload.db.kTables.size() << std::endl;
    std::cout << "  Categories count: " << workload.categories.size() << std::endl;

    Simulator simulator(workload);

    std::cout << "\nStarting 2PL simulation for " << workload.simulation_duration_ms << " ms..." << std::endl;
    simulator.RunFor(workload.simulation_duration_ms);

    std::cout << "\nSimulation Summary:" << std::endl;
    std::cout << "  Completed simulation time: " << simulator.GetCurrentTime() << " ms" << std::endl;
    std::cout << "  Total transactions generated: " << simulator.GetTransactions().size() << std::endl;

    size_t completed = 0;
    size_t aborted = 0;
    size_t in_flight = 0;
    double total_latency_ms = 0.0;

    for (const auto& txn : simulator.GetTransactions()) {
        if (txn->is_aborted) {
            aborted++;
        } else if (txn->end_timestamp.has_value()) {
            completed++;
            total_latency_ms += (txn->end_timestamp.value() - txn->start_timestamp);
        } else {
            in_flight++;
        }
    }

    std::cout << "  Completed transactions: " << completed << std::endl;
    std::cout << "  Aborted transactions: " << aborted << std::endl;
    std::cout << "  In-flight transactions: " << in_flight << std::endl;
    if (completed > 0) {
        std::cout << "  Average transaction latency: " << (total_latency_ms / completed) << " ms" << std::endl;
    }

    std::cout << "\nSample transaction details:" << std::endl;
    size_t sample_count = 0;
    for (const auto& txn : simulator.GetTransactions()) {
        std::cout << "  Txn " << txn->txn_id
                  << " (start: " << txn->start_timestamp << " ms, end: ";
        if (txn->end_timestamp.has_value()) {
            std::cout << txn->end_timestamp.value() << " ms";
        } else {
            std::cout << "N/A";
        }
        std::cout << ", aborted: " << (txn->is_aborted ? "YES" : "NO") << ")" << std::endl;

        if (++sample_count >= 10) break;
    }

    return 0;
}

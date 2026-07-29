#pragma once

#include <cstddef>
#include <iostream>
#include <vector>
#include "TxnCategory.h"

struct CategoryMetrics {
    size_t category_index{0};
    TxnCategory category;
    double weight{0.0};

    size_t total_count{0};
    size_t completed_count{0};
    size_t aborted_count{0};
    size_t in_flight_count{0};

    // Distribution of latencies for completed transactions in this category
    std::vector<double> latencies_ms;

    double GetAbortRate() const {
        if (total_count == 0) return 0.0;
        return static_cast<double>(aborted_count) / static_cast<double>(total_count);
    }

    double GetAverageLatencyMs() const {
        if (latencies_ms.empty()) return 0.0;
        double sum = 0.0;
        for (double l : latencies_ms) {
            sum += l;
        }
        return sum / latencies_ms.size();
    }
};

class SimulationResult {
public:
    double total_simulation_time_ms{0.0};
    size_t total_generated_txns{0};
    size_t total_completed_txns{0};
    size_t total_aborted_txns{0};
    size_t total_in_flight_txns{0};

    // Category metrics indexed by category index in workload
    std::vector<CategoryMetrics> category_metrics;

    void PrintSummary() const {
        std::cout << "\n====================================================\n";
        std::cout << "               2PL SIMULATION RESULTS               \n";
        std::cout << "====================================================\n";
        std::cout << "Simulation Duration : " << total_simulation_time_ms << " ms\n";
        std::cout << "Total Generated Txns: " << total_generated_txns << "\n";
        std::cout << "Total Completed Txns: " << total_completed_txns << "\n";
        std::cout << "Total Aborted Txns  : " << total_aborted_txns << "\n";
        std::cout << "Total In-Flight Txns: " << total_in_flight_txns << "\n";

        for (size_t i = 0; i < category_metrics.size(); ++i) {
            const auto& m = category_metrics[i];
            std::cout << "\n--- Category #" << i << " (Weight: " << m.weight << ") ---\n";
            std::cout << "  Read Latency Spec : " << m.category.read_only_locks_latency_ms << " ms\n";
            std::cout << "  Write Latency Spec: " << m.category.read_write_locks_latency_ms << " ms\n";
            std::cout << "  Total Txns        : " << m.total_count << "\n";
            std::cout << "  Completed Txns    : " << m.completed_count << "\n";
            std::cout << "  Aborted Txns      : " << m.aborted_count << "\n";
            std::cout << "  Abort Rate        : " << (m.GetAbortRate() * 100.0) << " %\n";
            std::cout << "  Avg Latency       : " << m.GetAverageLatencyMs() << " ms\n";
            std::cout << "  Latency Samples   : " << m.latencies_ms.size() << " samples\n";
        }
        std::cout << "====================================================\n";
    }
};

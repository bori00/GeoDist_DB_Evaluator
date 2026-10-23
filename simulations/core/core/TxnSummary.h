#pragma once

#include <cstddef>
#include <optional>

namespace sim_core {

/// What ConvergenceDriver and SimulationResult need to know about one transaction: its latest
/// attempt's outcome, nothing of its keys or conflicts. A simulator keeps one of these per
/// transaction for the whole run and lets the full transaction object go once it has finished.
struct TxnSummary {
    size_t category_index{0};
    double original_start_time_ms{0.0};
    /// Set when the transaction committed, or when it aborted for good.
    std::optional<double> end_timestamp;
    /// Aborted for good: the workload does not restart aborted transactions.
    bool is_aborted{false};
    /// Of the latest attempt; above 1 means the first attempt aborted.
    int attempt_count{1};
};

}  // namespace sim_core

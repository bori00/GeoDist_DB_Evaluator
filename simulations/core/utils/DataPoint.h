#pragma once

#include <vector>

namespace sim_core {

/**
 * @brief A single timestamped metric sample.
 *
 * Used both for raw per-transaction samples and for the bucketed series produced
 * by aggregate_into_time_buckets().
 *
 * The meaning of @c value depends on the series being measured:
 *   - latency series:    milliseconds (end_timestamp - start_timestamp)
 *   - abort-rate series: 1.0 for an aborted attempt, 0.0 for a committed one
 */
struct DataPoint {
    double timestamp;  ///< Sample time in milliseconds (usually a txn start timestamp).
    double value;      ///< Metric value; see above for per-series interpretation.
};

using DataPoints = std::vector<DataPoint>;

}  // namespace sim_core

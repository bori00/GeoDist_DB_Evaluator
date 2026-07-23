//
// Created by bori on 6/27/26.
//

#pragma once

#include <json/json.h>
#include <stdexcept>
#include <string>

namespace performance {
namespace environment {


/**
 *  Simplification: independently from the amount of data per transaction, we assume a constant
 *  read time for the case when the data is read from the same region where the compute node is located.
 *  We target transactions of a similar complexity as TPC-C NewOrder.
 *  As an example, on a 3-nodes cluster with nodes geographically close to each other
 *  such a transaction executes in <20 ms (e.g. see YugabyteDB measuremnets: https://docs.yugabyte.com/stable/benchmark/tpcc/high-scale-workloads/)
 *  we set the read time to be 1/3 of this: 6ms.
 */
const int kInRegionTxnReadTimeMs = 6;

const int kInRegionTxnWriteTimeMs = 6;

/**
 * Simplification: independently from the complexity of the transaction, we assume a constant
 * compute time - the time between acquiring the read set and computing the write set.
 * We target transactions of a similar complexity as TPC-C NewOrder.
 * As an example, on a 3-nodes cluster with nodes geographically close to each other
 * such a transaction executes in <20 ms (e.g. see YugabyteDB measuremnets: https://docs.yugabyte.com/stable/benchmark/tpcc/high-scale-workloads/)
 * we set the compute time to be 1/3 of this: 6ms.
 */
const int kComputeTimeMs = 6;


/**
 * The latency of a cross-region network round-trip. Estimated based on https://cloudping.co/.
 */
const int kWRTTMs = 200;

class Environment {
public:
    Environment(int in_region_txn_read_time_ms = performance::environment::kInRegionTxnReadTimeMs,
                int in_region_txn_write_time_ms = performance::environment::kInRegionTxnWriteTimeMs,
                int compute_time_ms = performance::environment::kComputeTimeMs,
                int wrtt_ms = performance::environment::kWRTTMs)
        : kInRegionTxnReadTimeMs(in_region_txn_read_time_ms),
          kInRegionTxnWriteTimeMs(in_region_txn_write_time_ms),
          kComputeTimeMs(compute_time_ms),
          kWRTTMs(wrtt_ms) {}

    int kInRegionTxnReadTimeMs;
    int kInRegionTxnWriteTimeMs;
    int kComputeTimeMs;
    int kWRTTMs;

    static Environment FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("Environment must be a JSON object");
        }
        int read_time = performance::environment::kInRegionTxnReadTimeMs;
        int write_time = performance::environment::kInRegionTxnWriteTimeMs;
        int compute_time = performance::environment::kComputeTimeMs;
        int wrtt = performance::environment::kWRTTMs;

        auto get_int = [](const Json::Value& obj, const std::string& key1, const std::string& key2, int default_val) -> int {
            if (obj.isMember(key1) && obj[key1].isNumeric()) {
                return obj[key1].asInt();
            }
            if (obj.isMember(key2) && obj[key2].isNumeric()) {
                return obj[key2].asInt();
            }
            return default_val;
        };

        read_time = get_int(val, "in_region_txn_read_time_ms", "kInRegionTxnReadTimeMs", read_time);
        write_time = get_int(val, "in_region_txn_write_time_ms", "kInRegionTxnWriteTimeMs", write_time);
        compute_time = get_int(val, "compute_time_ms", "kComputeTimeMs", compute_time);
        wrtt = get_int(val, "wrtt_ms", "kWRTTMs", wrtt);

        return Environment(read_time, write_time, compute_time, wrtt);
    }
};

inline const Environment kDefaultEnvironment{
    kInRegionTxnReadTimeMs,
    kInRegionTxnWriteTimeMs,
    kComputeTimeMs,
    kWRTTMs
};

}

using Environment = environment::Environment;
inline const Environment& kDefaultEnvironment = environment::kDefaultEnvironment;

}
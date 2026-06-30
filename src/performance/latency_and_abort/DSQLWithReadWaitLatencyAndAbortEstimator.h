//
// Created by bori on 6/26/26.
//

#pragma once

#include "LatencyAndAbortEstimator.h"
#include "TxnType.h"
#include <map>
#include <set>
#include <array>

#include "DSQLLatencyAndAbortEstimator.h"
#include "../workload/config/Environment.h"

namespace performance {

class DSQLWithReadWaitLatencyAndAbortEstimator {
public:
    DSQLWithReadWaitLatencyAndAbortEstimator(const DBSize& db_size, const Workload& workload);

private:
    DSQLLatencyAndAbortEstimator base_dsql_latency_and_abort_estimator;

    static constexpr std::array<double, 3> kWRTTThresholds = {0.33, 0.66, 1.0};
};

}
//
// Created by bori on 6/10/26.
//

#pragma once

namespace reliability {

class AbstractAvailabilityEvaluator {
public:
    virtual double GetAvailability(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_loseable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) = 0;
    AbstractAvailabilityEvaluator(double av_node, double failure_rate_years, double MTTR_years) :
        kAvNode(av_node), kFailureRateYears(failure_rate_years), kMTTRYears(MTTR_years) {}

protected:
    const double kAvNode; // The marginal availability of a node, i.e. the percentage of uptime.
    const double kFailureRateYears; // The failure rate *per node*, with a unit time of 1 year <=> The expected number of failures per year.
    const double kMTTRYears; // The mean time to recovery after a node failure, assuming active recovery, with a unit time of 1 year.

};

}
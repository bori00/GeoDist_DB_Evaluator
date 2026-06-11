//
// Created by bori on 6/10/26.
//

#pragma once

namespace reliability {

class AbstractAvailabilityEvaluator {
public:
    virtual double GetAvailability(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_loseable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) const = 0;

protected:
    AbstractAvailabilityEvaluator() {};
};

}
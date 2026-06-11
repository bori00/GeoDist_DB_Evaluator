//
// Created by bori on 6/11/26.
//

#ifndef GEODIST_DB_EVALUATOR_INDEPENDENTNODESAVAILABILITYCALCULATOR_H
#define GEODIST_DB_EVALUATOR_INDEPENDENTNODESAVAILABILITYCALCULATOR_H
#include "AbstractAvailabilityEvaluator.h"

namespace reliability {

class IndependentNodesAvailabilityEvaluator : public AbstractAvailabilityEvaluator {
public:
    using AbstractAvailabilityEvaluator::AbstractAvailabilityEvaluator;

    double GetAvailability(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices) override;

private:
    double GetAvailabilityWithNoLosableNodes(int node_count);

    double GetAvailabilityWithLosableNodes(int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool replicas_share_devices);
};

}


#endif //GEODIST_DB_EVALUATOR_INDEPENDENTNODESAVAILABILITYCALCULATOR_H
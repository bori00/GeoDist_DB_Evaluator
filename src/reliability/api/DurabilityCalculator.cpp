//
// Created by bori on 6/16/26.
//

#include "DurabilityCalculator.h"
#include "MTTRSuccessProbEvaluatorFactory.h"
#include <cmath>
#include <algorithm>
#include <stdexcept>

namespace reliability {

DurabilityCalculator::DurabilityCalculator(const AbstractEnvironment& environment, data_placement::PlacementType placement_type)
    : kEnvironment(environment),
      evaluator_(MTTRSuccessProbEvaluatorFactory::Create(placement_type, environment)) {}

double DurabilityCalculator::Calculate(const data_placement::PlacementStrategy& strategy, const DataUsage& usage) const {
    int max_losable_replicas = 0;
    int N = strategy.GetReplicasPerShardCount();
    
    if (usage.model == ReplicationModel::Sync) {
        max_losable_replicas = N - 1;
    } else if (usage.model == ReplicationModel::Quorum) {
        max_losable_replicas = N - usage.R;
    } else {
        throw std::invalid_argument("Unknown replication model.");
    }

    double prob_mttr = evaluator_->GetMTTRSuccessProb(strategy, max_losable_replicas);
    return std::pow(prob_mttr, 1.0 / kEnvironment.GetMTTRYears());
}

}

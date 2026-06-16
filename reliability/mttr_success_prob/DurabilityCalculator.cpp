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
    int max_losable = 0;
    int N = strategy.GetReplicasPerShardCount();
    
    if (usage.model == ReplicationModel::Sync) {
        max_losable = N - 1;
    } else if (usage.model == ReplicationModel::Quorum) {
        max_losable = N - usage.R;
    } else {
        throw std::invalid_argument("Unknown replication model.");
    }

    auto cloned_strategy = strategy.CloneWithMaxLosable(max_losable);
    double prob_mttr = evaluator_->GetMTTRSuccessProb(*cloned_strategy);
    return std::pow(prob_mttr, 1.0 / kEnvironment.GetMTTRYears());
}

}

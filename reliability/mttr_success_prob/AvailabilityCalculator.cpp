//
// Created by bori on 6/16/26.
//

#include "AvailabilityCalculator.h"
#include "MTTRSuccessProbEvaluatorFactory.h"
#include <algorithm>
#include <stdexcept>

namespace reliability {

AvailabilityCalculator::AvailabilityCalculator(const AbstractEnvironment& environment, data_placement::PlacementType placement_type)
    : kEnvironment(environment),
      evaluator_(MTTRSuccessProbEvaluatorFactory::Create(placement_type, environment)) {}

double AvailabilityCalculator::Calculate(const data_placement::PlacementStrategy& strategy, const DataUsage& usage) const {
    int max_losable = 0;
    if (usage.model == ReplicationModel::Sync) {
        max_losable = 0;
    } else if (usage.model == ReplicationModel::Quorum) {
        int K = std::max(usage.R, usage.W);
        int N = strategy.GetReplicasPerShardCount();
        max_losable = N - K;
    } else {
        throw std::invalid_argument("Unknown replication model.");
    }

    auto cloned_strategy = strategy.CloneWithMaxLosable(max_losable);
    return evaluator_->GetMTTRSuccessProb(*cloned_strategy);
}

}

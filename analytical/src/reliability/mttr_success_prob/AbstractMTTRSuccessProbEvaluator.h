//
// Created by bori on 6/10/26.
//

#pragma once
#include "PlacementStrategy.h"

#include <boost/math/special_functions/binomial.hpp>

namespace reliability {

class AbstractMTTRSuccessProbEvaluator {
public:
    virtual double GetMTTRSuccessProb(const data_placement::PlacementStrategy& placement_strategy, int max_losable_replicas) const = 0;

    static constexpr double kProbabilityThreshold = 1e-18;

    static double SafeBinomialCoefficient(int n, int k) {
        if (k < 0 || k > n) {
            return 0.0;
        }
        return boost::math::binomial_coefficient<double>(n, k);
    }

protected:
    AbstractMTTRSuccessProbEvaluator() {};
};

}

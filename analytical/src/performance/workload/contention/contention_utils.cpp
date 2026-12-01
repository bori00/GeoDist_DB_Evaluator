//
// Created by bori on 6/29/26.
//

#include "contention_utils.h"
#include <boost/math/special_functions/binomial.hpp>

namespace performance {

    double GetProbOfKeyOverlap
    (unsigned int total_key_count, unsigned int key_set_1_count, unsigned int key_set_2_count) {
        if (key_set_1_count == 0 || key_set_2_count == 0 || total_key_count == 0) {
            return 0.0;
        }
        assert (key_set_1_count <= total_key_count);
        assert (key_set_2_count <= total_key_count);

        if (total_key_count - key_set_1_count < key_set_2_count) {
            return 1.0;
        }

        auto no_overlap_combinations = boost::math::binomial_coefficient<double>(
            total_key_count - key_set_1_count, 
            key_set_2_count
        );
        auto total_combinations = boost::math::binomial_coefficient<double>(
            total_key_count, 
            key_set_2_count
        );

        // Note: (no_overlap_combinations / total_combinations) should always be betwene 0 and 1,
        // so this should not overflow
        // The risk is only loosing precision and approximating a very low number with 0.0,
        // but this is ok from our application's perspective.

        return 1.0 - (no_overlap_combinations / total_combinations);
    }

}

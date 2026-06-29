//
// Created by bori on 6/29/26.
//

#include "contention_utils.h"
#include <boost/math/special_functions/binomial.hpp>
#include <algorithm>

namespace performance {

double GetProbOfKeyOverlap(int total_key_count, int key_set_1_count, int key_set_2_count) {
    if (key_set_1_count <= 0 || key_set_2_count <= 0 || total_key_count <= 0) {
        return 0.0;
    }
    if (key_set_1_count > total_key_count) key_set_1_count = total_key_count;
    if (key_set_2_count > total_key_count) key_set_2_count = total_key_count;

    if (total_key_count - key_set_1_count < key_set_2_count) {
        return 1.0;
    }
    double no_overlap_combinations = boost::math::binomial_coefficient<double>(total_key_count - key_set_1_count, key_set_2_count);
    double total_combinations = boost::math::binomial_coefficient<double>(total_key_count, key_set_2_count);

    return 1.0 - (no_overlap_combinations / total_combinations);
}

}

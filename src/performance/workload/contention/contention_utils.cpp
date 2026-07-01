//
// Created by bori on 6/29/26.
//

#include "contention_utils.h"
#include <boost/math/special_functions/binomial.hpp>
#include <algorithm>

namespace performance {

double BinomialCoefficient(int64_t n, int k) {
    if (k < 0 || k > n || n < 0) return 0.0;
    if (k == 0) return 1.0;
    if (k > n / 2) k = n - k;
    double result = 1.0;
    for (int i = 1; i <= k; ++i) {
        result *= (n - k + i);
        result /= i;
    }
    return result;
}

double GetProbOfKeyOverlap(int64_t total_key_count, int key_set_1_count, int key_set_2_count) {
    if (key_set_1_count <= 0 || key_set_2_count <= 0 || total_key_count <= 0) {
        return 0.0;
    }
    if (key_set_1_count > total_key_count) key_set_1_count = total_key_count;
    if (key_set_2_count > total_key_count) key_set_2_count = total_key_count;

    if (total_key_count - key_set_1_count < key_set_2_count) {
        return 1.0;
    }
    double no_overlap_combinations = BinomialCoefficient(total_key_count - key_set_1_count, key_set_2_count);
    double total_combinations = BinomialCoefficient(total_key_count, key_set_2_count);

    return 1.0 - (no_overlap_combinations / total_combinations);
}

}

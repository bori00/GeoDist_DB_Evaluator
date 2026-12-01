//
// Created by bori on 6/26/26.
//

#pragma once

#include <utility>

namespace performance {

template <typename T>
struct ValueAndProb {
    T value;
    double prob;

    ValueAndProb(T v, double p) : value(v), prob(p) {}

    ValueAndProb(const ValueAndProb &other)
        : value(other.value),
          prob(other.prob) {
    }

    ValueAndProb(ValueAndProb &&other) noexcept
        : value(std::move(other.value)),
          prob(other.prob) {
    }

    ValueAndProb & operator=(const ValueAndProb &other) {
        if (this == &other)
            return *this;
        value = other.value;
        prob = other.prob;
        return *this;
    }

    ValueAndProb & operator=(ValueAndProb &&other) noexcept {
        if (this == &other)
            return *this;
        value = std::move(other.value);
        prob = other.prob;
        return *this;
    }

    bool operator < (const ValueAndProb& other) const {
        return this->value < other.value;
    }

    bool operator == (const ValueAndProb& other) const {
        return this->value == other.value && this->prob == other.prob;
    }
};

} // namespace performance

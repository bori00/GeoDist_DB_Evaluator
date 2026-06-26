//
// Created by bori on 6/26/26.
//

#pragma once
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace performance {

template <typename T>
struct ValueAndProb {
    T value;
    double prob;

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

    bool operator < (const ValueAndProb& other)
    {
        return this->value < other.value;
    };
};

class Latency {
    virtual ~Latency() = default;
};

class ConstantLatency : public Latency {
public:
    explicit ConstantLatency(double k_latency_ms)
        : kLatencyMs(k_latency_ms) {
    }

    const double kLatencyMs;
};

class DistributionOfLatency : public Latency {
public:
    DistributionOfLatency(const std::vector<ValueAndProb<double>> values_and_probs) :
        kIncSortedValuesAndProbs(GetSortedValuesAndProbs(values_and_probs)),
        percentiles()
        {
    }


private:
    static const std::vector<double> kPercentileBoundaries = {0.25, 0.50, 0.75, 0.9, 0.99, 1.0};
    const std::vector<ValueAndProb<double>> kIncSortedValuesAndProbs;
    const std::unordered_map<double, double> kPercentiles;

    static std::vector<ValueAndProb<double>> GetSortedValuesAndProbs(const std::vector<ValueAndProb<double>>& values_and_probs) {
        std::vector<ValueAndProb<double>> sortedValuesAndProbs(values_and_probs);
        sort(sortedValuesAndProbs.begin(), sortedValuesAndProbs.end());
        return sortedValuesAndProbs;
    }

    static std::vector<double> GetPercentiles(const std::vector<ValueAndProb<double>>& values_and_probs) {

    }
};


class LatencyEstimator {

};

}

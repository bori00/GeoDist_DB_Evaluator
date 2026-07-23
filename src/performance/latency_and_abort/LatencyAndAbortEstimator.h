//
// Created by bori on 6/26/26.
//

#pragma once
#include <unordered_map>
#include <map>
#include <vector>
#include <set>
#include <algorithm>
#include <stdexcept>
#include <memory>

#include "Workload.h"
#include "DBSize.h"
#include "AbortRate.h"
#include "ConflictProbEvaluator.h"
#include "../workload/config/Environment.h"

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

    bool operator < (const ValueAndProb& other)
    {
        return this->value < other.value;
    };
};

class Latency {
public:
    virtual ~Latency() = default;
    virtual const std::vector<ValueAndProb<double>>& GetDistribution() const = 0;
    virtual double GetAverage() const = 0;
};

class ConstantLatency : public Latency {
public:
    explicit ConstantLatency(double k_latency_ms)
        : kLatencyMs(k_latency_ms), kDistribution({{k_latency_ms, 1.0}}) {
    }

    const double kLatencyMs;

    const std::vector<ValueAndProb<double>>& GetDistribution() const override {
        return kDistribution;
    }

    double GetAverage() const override {
        return kLatencyMs;
    }

    ConstantLatency Shift(double shift_ms) const {
        return ConstantLatency(shift_ms + kLatencyMs);
    }

private:
    const std::vector<ValueAndProb<double>> kDistribution;
};

class DistributionOfLatency : public Latency {
public:
    DistributionOfLatency() : DistributionOfLatency({ValueAndProb<double>(0.0, 1.0)}) {}

    DistributionOfLatency(ConstantLatency constant_latency) : DistributionOfLatency({ValueAndProb<double>(constant_latency.kLatencyMs, 1.0)}) {}

    explicit DistributionOfLatency(const std::vector<ValueAndProb<double>>& values_and_probs) :
        kIncSortedValuesAndProbs(GetSortedValuesAndProbs(values_and_probs)),
        kPercentiles(GetPercentiles(kIncSortedValuesAndProbs)) {
    }

    explicit DistributionOfLatency(const std::map<double, double>& values_and_probs) :
        kIncSortedValuesAndProbs(MapToSortedVector(values_and_probs)),
        kPercentiles(GetPercentiles(kIncSortedValuesAndProbs)) {
    }

    DistributionOfLatency(const DistributionOfLatency& distribution_of_latency) :
        kIncSortedValuesAndProbs(distribution_of_latency.kIncSortedValuesAndProbs),
        kPercentiles(distribution_of_latency.kPercentiles)
    {}

    double GetPercentile(double boundary) const {
        auto it = kPercentiles.find(boundary);
        if (it != kPercentiles.end()) {
            return it->second;
        }
        throw std::invalid_argument("Requested percentile boundary not found in precalculated boundaries");
    }

    const std::unordered_map<double, double>& GetPercentiles() const {
        return kPercentiles;
    }

    const std::vector<ValueAndProb<double>>& GetDistribution() const override {
        return kIncSortedValuesAndProbs;
    }

    double GetAverage() const override {
        double avg = 0.0;
        for (const auto& vp : kIncSortedValuesAndProbs) {
            avg += vp.value * vp.prob;
        }
        return avg;
    }

    DistributionOfLatency Shift(double shift_ms) const {
        std::vector<ValueAndProb<double>> shifted_values;
        shifted_values.reserve(kIncSortedValuesAndProbs.size());
        for (const auto& vp : kIncSortedValuesAndProbs) {
            shifted_values.emplace_back(vp.value + shift_ms, vp.prob);
        }
        return DistributionOfLatency(shifted_values);
    }

    DistributionOfLatency FilterOutValueAndNormalize(
        double target_value,
        double fallback_value,
        double buffer = 1e-9) const {
        std::vector<ValueAndProb<double>> filtered;
        double total_prob = 0.0;
        for (const auto& vp : kIncSortedValuesAndProbs) {
            bool matches_target = false;
            if (std::isinf(target_value)) {
                matches_target = std::isinf(vp.value) && (std::signbit(target_value) == std::signbit(vp.value));
            } else {
                matches_target = (std::abs(vp.value - target_value) <= buffer);
            }

            if (!matches_target) {
                filtered.push_back(vp);
                total_prob += vp.prob;
            }
        }
        if (total_prob > 1e-9) {
            for (auto& vp : filtered) {
                vp.prob /= total_prob;
            }
        } else {
            filtered.clear();
            filtered.push_back({fallback_value, 1.0});
        }
        return DistributionOfLatency(filtered);
    }

    DistributionOfLatency FilterOutZeroAndNormalize(double fallback_value, double buffer = 1e-9) const {
        return FilterOutValueAndNormalize(0.0, fallback_value, buffer);
    }

    DistributionOfLatency Normalize() const {
        double total_prob = 0.0;
        for (const auto& vp : kIncSortedValuesAndProbs) {
            total_prob += vp.prob;
        }
        if (total_prob < 1e-9) {
            throw std::runtime_error("Cannot normalize a distribution with total probability close to 0");
        }
        std::vector<ValueAndProb<double>> normalized;
        normalized.reserve(kIncSortedValuesAndProbs.size());
        for (const auto& vp : kIncSortedValuesAndProbs) {
            normalized.emplace_back(vp.value, vp.prob / total_prob);
        }
        return DistributionOfLatency(normalized);
    }

    std::vector<ValueAndProb<double>>& GetSortedValuesAndProbs();

private:
    static inline const std::vector<double> kPercentileBoundaries = {0.25, 0.50, 0.75, 0.9, 0.99, 1.0};
    const std::vector<ValueAndProb<double>> kIncSortedValuesAndProbs;
    const std::unordered_map<double, double> kPercentiles;

    static std::vector<ValueAndProb<double>> GetSortedValuesAndProbs(const std::vector<ValueAndProb<double>>& values_and_probs) {
        std::vector<ValueAndProb<double>> sortedValuesAndProbs(values_and_probs);
        std::sort(sortedValuesAndProbs.begin(), sortedValuesAndProbs.end());
        return sortedValuesAndProbs;
    }

    static std::vector<ValueAndProb<double>> MapToSortedVector(const std::map<double, double>& values_and_probs) {
        std::vector<ValueAndProb<double>> sorted_vps;
        sorted_vps.reserve(values_and_probs.size());
        for (const auto& pair : values_and_probs) {
            sorted_vps.emplace_back(pair.first, pair.second);
        }
        return sorted_vps;
    }

    static std::unordered_map<double, double> GetPercentiles(const std::vector<ValueAndProb<double>>& sorted_values_and_probs) {
        std::unordered_map<double, double> percentiles;
        if (sorted_values_and_probs.empty()) {
            return percentiles;
        }

        double cum_prob = 0.0;
        size_t idx = 0;
        for (double boundary : kPercentileBoundaries) {
            while (idx < sorted_values_and_probs.size() - 1 && cum_prob + sorted_values_and_probs[idx].prob < boundary - 1e-9) {
                cum_prob += sorted_values_and_probs[idx].prob;
                idx++;
            }
            percentiles[boundary] = sorted_values_and_probs[idx].value;
        }

        return percentiles;
    }
};


class LatencyAndAbortEstimator {
public:
    LatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment);

    virtual ~LatencyAndAbortEstimator() = default;

    virtual std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const = 0;

    virtual std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const = 0;

    virtual std::vector<std::shared_ptr<AbortRate>> GetAbortRateForTransactionTypes() const = 0;

    virtual std::vector<std::shared_ptr<Latency>> GetOverallLatencyForTransactionTypes();

    ConflictProbability GetConflictProbability(const TxnType& blocker, const TxnType& blocked) const;
    ConflictProbability GetConflictProbability(size_t blocker_idx, size_t blocked_idx) const;
    const std::vector<std::vector<ConflictProbability>>& GetConflictMatrix() const;

protected:
    const std::shared_ptr<const DBSize> kDBSize;
    const Workload kWorkload;
    const Environment kEnvironment;
    
    // blocker_blocked_conflict_matrix_[i][j] represents:
    //   - first index [i]: blocker transaction type index
    //   - second index [j]: blocked transaction type index
    std::vector<std::vector<ConflictProbability>> blocker_blocked_conflict_matrix_;

private:
    int GetTransactionTypeIndex(const TxnType& txn_type) const;
};

template <typename CategoryT>
class CachingCategoricalLatencyAndAbortEstimator : public LatencyAndAbortEstimator {
public:
    CachingCategoricalLatencyAndAbortEstimator(std::shared_ptr<const DBSize> db_size, const Workload& workload, const Environment& environment = kDefaultEnvironment)
        : LatencyAndAbortEstimator(std::move(db_size), workload, environment) {
    }

    void PopulateCache() {
        for (const auto& txn_type_data : kWorkload.kTxnTypes) {
            CategoryT category(txn_type_data.kTxnType, kEnvironment);
            category.CalculateLatencies();
            categories_cache.insert(category);
        }
    }

    std::vector<std::shared_ptr<Latency>> GetSuccessLatencyForTransactionTypes() const override {
        std::vector<std::shared_ptr<Latency>> results;
        results.reserve(kWorkload.kTxnTypes.size());
        for (const auto& txn_type_data : kWorkload.kTxnTypes) {
            CategoryT relevant_geo(txn_type_data.kTxnType, kEnvironment);
            auto it = categories_cache.find(relevant_geo);
            if (it != categories_cache.end()) {
                results.push_back(it->success_latency_ptr);
            } else {
                throw std::invalid_argument("Transaction category not found in cache");
            }
        }
        return results;
    }

    std::vector<std::shared_ptr<Latency>> GetAbortLatencyForTransactionTypes() const override {
        std::vector<std::shared_ptr<Latency>> results;
        results.reserve(kWorkload.kTxnTypes.size());
        for (const auto& txn_type_data : kWorkload.kTxnTypes) {
            CategoryT relevant_geo(txn_type_data.kTxnType, kEnvironment);
            auto it = categories_cache.find(relevant_geo);
            if (it != categories_cache.end()) {
                results.push_back(it->abort_latency_ptr);
            } else {
                throw std::invalid_argument("Transaction category not found in cache");
            }
        }
        return results;
    }

protected:
    std::set<CategoryT> categories_cache;
};

}

#pragma once

#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace sim_core {

/// Default workload seed, shared by all simulators: a run without --seed is reproducible.
inline constexpr uint32_t kDefaultWorkloadSeed = 42;
/// Txn ids of the RO stream start here, so the RW stream's ids match an RO-free run.
inline constexpr uint64_t kRoStreamTxnIdBase = uint64_t{1} << 62;
/// Seed offsets for the RO stream's own generators.
inline constexpr uint32_t kRoStreamSeedOffset = 0xC2B2AE35u;
inline constexpr uint32_t kRoStreamHomeRegionSeedOffset = 0x27D4EB2Fu;

/**
 * A workload's arrivals as one stream, or as an RW and an RO stream.
 *
 * A workload mixing RO and RW categories gets two: the RO categories arrive at their own rate and
 * draw from generators of their own, so the RW transactions -- categories, keys, arrival times --
 * are exactly those of the same workload without the RO categories. Two file formats:
 *  - with ro_txn_per_second: txn_per_second and the RW weights are the RO-free workload's as is,
 *    the RO weights are relative to the RO stream. The RW stream is then exact by construction.
 *  - without it (folded): txn_per_second is the total and the weights fractions of it. Each
 *    stream gets its share of the rate, rounded to 12 significant digits so that e.g. 150 * 2/3
 *    is exactly 100 rather than one ulp off, which would shift every RW arrival.
 * Workloads with only one kind of category stay a single stream, with the weights as given.
 */
class TxnStreams {
public:
    TxnStreams() = default;

    /// One stream over every category, with @p weights as given.
    static TxnStreams Single(const std::vector<double>& weights, double txn_per_second) {
        TxnStreams s;
        s.total_weights_ = weights;
        s.rw_tps_ = txn_per_second;
        std::vector<double> w = weights.empty() ? std::vector<double>{1.0} : weights;
        s.rw_dist_ = std::discrete_distribution<size_t>(w.begin(), w.end());
        s.is_ro_.assign(weights.size(), false);
        return s;
    }

    /// @param is_ro, weights Per category, as loaded.
    /// @param ro_txn_per_second The JSON field, if present.
    /// @throws std::invalid_argument if ro_txn_per_second is given without both kinds of category.
    static TxnStreams FromWorkload(const std::vector<bool>& is_ro, const std::vector<double>& weights,
                                   double txn_per_second, std::optional<double> ro_txn_per_second,
                                   const std::string& name) {
        double rw_sum = 0.0, ro_sum = 0.0;
        for (size_t i = 0; i < weights.size(); ++i) (is_ro[i] ? ro_sum : rw_sum) += weights[i];

        if (ro_txn_per_second) {
            if (*ro_txn_per_second <= 0.0) return Single(weights, txn_per_second);
            if (rw_sum <= 0.0 || ro_sum <= 0.0) {
                throw std::invalid_argument("Workload '" + name + "': ro_txn_per_second needs both "
                                            "read-only and read-write categories");
            }
            return Separate(is_ro, weights, txn_per_second, *ro_txn_per_second);
        }
        if (rw_sum <= 0.0 || ro_sum <= 0.0) return Single(weights, txn_per_second);
        auto round12 = [](double x) { return std::stod(std::format("{:.12g}", x)); };
        return Separate(is_ro, weights, round12(txn_per_second * rw_sum / (rw_sum + ro_sum)),
                        round12(txn_per_second * ro_sum / (rw_sum + ro_sum)));
    }

    bool HasSeparateRoStream() const { return ro_tps_ > 0.0; }
    /// The RW stream's rate: every category's, if there is no separate RO stream.
    double RwTxnPerSecond() const { return rw_tps_; }
    double RoTxnPerSecond() const { return ro_tps_; }
    /// Without a separate RO stream, exactly the workload's txn_per_second.
    double TotalTxnPerSecond() const { return rw_tps_ + ro_tps_; }
    /// Each category's weight as a fraction of TotalTxnPerSecond(); as given for a single stream.
    const std::vector<double>& TotalWeights() const { return total_weights_; }
    /// Whether category @p i arrives on the separate RO stream.
    bool IsRoStreamCategory(size_t i) const { return HasSeparateRoStream() && is_ro_[i]; }

    size_t NextRwCategory(std::mt19937& rng) const {
        size_t i = rw_dist_(rng);
        return HasSeparateRoStream() ? rw_indices_[i] : i;
    }
    size_t NextRoCategory(std::mt19937& rng) const {
        if (!HasSeparateRoStream()) throw std::logic_error("Workload has no separate RO stream");
        return ro_indices_[ro_dist_(rng)];
    }

private:
    static TxnStreams Separate(const std::vector<bool>& is_ro, const std::vector<double>& weights,
                               double rw_tps, double ro_tps) {
        TxnStreams s;
        s.is_ro_ = is_ro;
        s.rw_tps_ = rw_tps;
        s.ro_tps_ = ro_tps;
        std::vector<double> rw_weights, ro_weights;
        double rw_sum = 0.0, ro_sum = 0.0;
        for (size_t i = 0; i < weights.size(); ++i) {
            if (is_ro[i]) {
                s.ro_indices_.push_back(i);
                ro_weights.push_back(weights[i]);
                ro_sum += weights[i];
            } else {
                s.rw_indices_.push_back(i);
                rw_weights.push_back(weights[i]);
                rw_sum += weights[i];
            }
        }
        // Built from the weights as given, so the RW draws match an RO-free run.
        s.rw_dist_ = std::discrete_distribution<size_t>(rw_weights.begin(), rw_weights.end());
        s.ro_dist_ = std::discrete_distribution<size_t>(ro_weights.begin(), ro_weights.end());
        const double total = rw_tps + ro_tps;
        for (size_t i = 0; i < weights.size(); ++i) {
            s.total_weights_.push_back(weights[i] * (is_ro[i] ? ro_tps / (ro_sum * total)
                                                              : rw_tps / (rw_sum * total)));
        }
        return s;
    }

    std::vector<bool> is_ro_;
    std::vector<double> total_weights_;
    double rw_tps_{0.0};
    double ro_tps_{0.0};
    std::vector<size_t> rw_indices_;
    std::vector<size_t> ro_indices_;
    mutable std::discrete_distribution<size_t> rw_dist_;
    mutable std::discrete_distribution<size_t> ro_dist_;
};

}  // namespace sim_core

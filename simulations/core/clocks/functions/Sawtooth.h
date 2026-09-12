#pragma once

#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulations/core/clocks/functions/TimeFunction.h"

// A per-region quantity that restarts at every clock sync and ramps linearly until the next one.
// Syncs happen every interval_ms: region r syncs at sync_offsets_ms[r] + k * interval_ms. Without
// offsets, each region gets a fixed pseudo-random one, so the regions' daemons do not poll in
// lockstep. Two sawtooths with the same interval and offsets sync at the same instants. With tau
// the time since the region's last sync and T the interval,
//
//   value(tau) = start + gain * tau / T
//
// where gain, the rise over that interval, is gain_ms, plus the region's own drift, plus a
// per-interval offset in [-per_interval_jitter_ms, +per_interval_jitter_ms]. A region's drift is
// fixed: its magnitude lies in [min_region_drift_ms, max_region_drift_ms], and it is positive (a fast
// clock) for an odd region id and negative (a slow clock) for an even one.
//
//   clock uncertainty:  start = base_epsilon, gain = max_epsilon - base_epsilon, no drift, no jitter
//   clock error:        start = sync_error,   gain = 0, drift and jitter as configured
//
// A pure function of region and time: readable at any time, in any order, drawing from no RNG stream.

namespace sim_core::functions {

class Sawtooth : public TimeFunction {
public:
    Sawtooth() = default;

    /// @param sync_offsets_ms Each region's first sync, in [0, interval_ms); empty for the default.
    /// @throws std::runtime_error if the interval is not positive, the drift range is not
    ///         0 <= min <= max, the jitter is negative, or an offset lies outside [0, interval_ms).
    Sawtooth(double interval_ms, double start_ms, double gain_ms, double min_region_drift_ms,
             double max_region_drift_ms, double per_interval_jitter_ms,
             std::vector<double> sync_offsets_ms = {})
        : interval_ms_(interval_ms),
          start_ms_(start_ms),
          gain_ms_(gain_ms),
          min_region_drift_ms_(min_region_drift_ms),
          max_region_drift_ms_(max_region_drift_ms),
          per_interval_jitter_ms_(per_interval_jitter_ms),
          sync_offsets_ms_(std::move(sync_offsets_ms)) {
        if (interval_ms <= 0.0) {
            throw std::runtime_error("'sync_interim_time_ms' must be positive");
        }
        if (!(min_region_drift_ms >= 0.0 && min_region_drift_ms <= max_region_drift_ms)) {
            throw std::runtime_error("A sawtooth's drift range needs 0 <= 'min_drift_ms' <= "
                                     "'max_drift_ms'");
        }
        if (per_interval_jitter_ms < 0.0) {
            throw std::runtime_error("A sawtooth's jitter must not be negative");
        }
        for (double offset : sync_offsets_ms_) {
            if (!(offset >= 0.0 && offset < interval_ms)) {
                throw std::runtime_error("Each of 'sync_offsets_ms' must lie in [0, "
                                         "'sync_interim_time_ms')");
            }
        }
    }

    /// A sawtooth never touches @p rng.
    double ValueAt(uint32_t region_id, double now_ms, std::mt19937& /*rng*/) const override {
        return ValueAt(region_id, now_ms);
    }

    double ValueAt(uint32_t region_id, double now_ms) const {
        return start_ms_ + GainMs(region_id, SyncIndex(region_id, now_ms)) *
                               (TimeSinceSyncMs(region_id, now_ms) / interval_ms_);
    }

    /// Rise of @p region_id's sawtooth over sync interval @p sync_index.
    double GainMs(uint32_t region_id, int64_t sync_index) const {
        double gain = gain_ms_ + RegionDriftMs(region_id);
        if (per_interval_jitter_ms_ != 0.0) {
            gain += per_interval_jitter_ms_ * SignedUniform(region_id, kIntervalStream,
                                                        static_cast<uint64_t>(sync_index));
        }
        return gain;
    }

    /// Region @p region_id's fixed drift over an interval, before the per-interval jitter.
    double RegionDriftMs(uint32_t region_id) const {
        if (max_region_drift_ms_ == 0.0) return 0.0;
        const double draw = std::abs(SignedUniform(region_id, kRegionDriftStream, 0));
        const double magnitude =
            min_region_drift_ms_ + draw * (max_region_drift_ms_ - min_region_drift_ms_);
        return region_id % 2 == 1 ? magnitude : -magnitude;
    }

    /// Smallest rise over any region's interval.
    double MinGainMs() const { return gain_ms_ - max_region_drift_ms_ - per_interval_jitter_ms_; }

    /// Largest |value| reachable: at the end of an interval, rising at full speed.
    double MaxAbsValueMs() const {
        return std::abs(start_ms_) + std::abs(gain_ms_) + max_region_drift_ms_ +
               per_interval_jitter_ms_;
    }

    /// Time since @p region_id last synchronised, in [0, interval).
    double TimeSinceSyncMs(uint32_t region_id, double now_ms) const {
        double position = std::fmod(PhaseOf(region_id) + now_ms, interval_ms_);
        if (position < 0.0) position += interval_ms_;
        return position;
    }

    /// Index of the sync interval holding @p now_ms in @p region_id; it grows by one at each sync.
    int64_t SyncIndex(uint32_t region_id, double now_ms) const {
        double since_sync = TimeSinceSyncMs(region_id, now_ms);
        return std::llround((PhaseOf(region_id) + now_ms - since_sync) / interval_ms_);
    }

    double interval_ms() const { return interval_ms_; }
    double start_ms() const { return start_ms_; }
    double gain_ms() const { return gain_ms_; }
    double min_region_drift_ms() const { return min_region_drift_ms_; }
    double max_region_drift_ms() const { return max_region_drift_ms_; }
    double per_interval_jitter_ms() const { return per_interval_jitter_ms_; }
    /// Empty when the regions use the default offsets.
    const std::vector<double>& sync_offsets_ms() const { return sync_offsets_ms_; }

    std::unique_ptr<TimeFunction> Clone() const override {
        return std::make_unique<Sawtooth>(*this);
    }

    std::string Describe() const override {
        return "sawtooth from " + std::to_string(start_ms_) + " ms, gain " +
               std::to_string(gain_ms_) + " +- [" + std::to_string(min_region_drift_ms_) + ", " +
               std::to_string(max_region_drift_ms_) + "] (per region) +- " +
               std::to_string(per_interval_jitter_ms_) +
               " (per interval) ms over " + std::to_string(interval_ms_) + " ms" +
               DescribeOffsets();
    }

private:
    /// Fixed, like the regions' phases, so a run is reproducible without carrying a seed.
    static constexpr uint64_t kSeed = 42;
    static constexpr uint64_t kIntervalStream = 2;
    static constexpr uint64_t kRegionDriftStream = 3;

    /// Region @p region_id's time since sync is (PhaseOf + now) mod interval.
    double PhaseOf(uint32_t region_id) const {
        if (!sync_offsets_ms_.empty()) {
            if (region_id >= sync_offsets_ms_.size()) {
                throw std::out_of_range("'sync_offsets_ms' has no entry for region " +
                                        std::to_string(region_id));
            }
            return -sync_offsets_ms_[region_id];
        }
        uint32_t h = region_id * 2654435761u;   // Knuth multiplicative hash
        h ^= h >> 16;
        return interval_ms_ * (static_cast<double>(h) / 4294967296.0);
    }

    std::string DescribeOffsets() const {
        if (sync_offsets_ms_.empty()) return "";
        std::string out = ", syncing at offsets [";
        for (size_t i = 0; i < sync_offsets_ms_.size(); ++i) {
            out += (i ? ", " : "") + std::to_string(sync_offsets_ms_[i]);
        }
        return out + "] ms";
    }

    /// SplitMix64's finaliser: a bijection that scatters nearby inputs across the whole range.
    static uint64_t Mix(uint64_t z) {
        z += 0x9e3779b97f4a7c15ULL;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    /// Uniform on [-1, 1), determined by (region, stream, key) alone.
    static double SignedUniform(uint32_t region_id, uint64_t stream, uint64_t key) {
        uint64_t h = Mix(Mix(Mix(kSeed ^ stream) ^ region_id) ^ key);
        return 2.0 * (static_cast<double>(h >> 11) * 0x1.0p-53) - 1.0;
    }

    double interval_ms_{0.0};
    double start_ms_{0.0};
    double gain_ms_{0.0};
    double min_region_drift_ms_{0.0};
    double max_region_drift_ms_{0.0};
    double per_interval_jitter_ms_{0.0};
    std::vector<double> sync_offsets_ms_;
};

}  // namespace sim_core::functions

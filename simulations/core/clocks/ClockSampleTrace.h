#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace sim_core {

/**
 * @brief Every clock sample a run drew, tagged with the region and the time it was drawn at.
 *
 * Purely a side channel: it records what the clock model returned and never touches a
 * generator, so a traced run and an untraced one produce identical results. Tracing is off
 * unless a batch runner turns it on, and an untraced run pays one null check per sample.
 *
 * Workloads hold it by shared_ptr because the simulators take their workload by value: the
 * copy that actually runs has to write into the same log the batch runner later exports.
 *
 * A trace logs one quantity unless further ones are named with AddSeries(); a trace with named
 * series exports a "series" column, and the plot stacks one panel per series.
 */
class ClockSampleTrace {
public:
    struct Sample {
        double time_ms;
        uint32_t region_id;
        double value_ms;
        uint32_t series{0};
    };

    /// Names a quantity to log; returns its id for Record(). @p label must not contain a comma.
    uint32_t AddSeries(std::string label) {
        if (label.find(',') != std::string::npos) {
            throw std::invalid_argument("A clock sample series label must not contain a comma");
        }
        series_labels_.push_back(std::move(label));
        return static_cast<uint32_t>(series_labels_.size() - 1);
    }

    void Record(uint32_t region_id, double time_ms, double value_ms) {
        samples_.push_back({time_ms, region_id, value_ms, 0});
    }

    void Record(uint32_t series, uint32_t region_id, double time_ms, double value_ms) {
        if (series >= series_labels_.size()) {
            throw std::out_of_range("Clock sample series was not added");
        }
        samples_.push_back({time_ms, region_id, value_ms, series});
    }

    bool empty() const { return samples_.empty(); }
    size_t size() const { return samples_.size(); }
    const std::vector<Sample>& samples() const { return samples_; }

    /// Writes every sample, in draw order, as "time_ms,region_id,value_ms", followed by the
    /// series label when series were named.
    void ExportCsv(const std::filesystem::path& path) const {
        std::ofstream out(path);
        if (!out.is_open()) {
            throw std::runtime_error("Could not open clock sample trace file: " + path.string());
        }
        const bool named = !series_labels_.empty();
        out << (named ? "time_ms,region_id,value_ms,series\n" : "time_ms,region_id,value_ms\n");
        out << std::setprecision(10);
        for (const auto& s : samples_) {
            out << s.time_ms << ',' << s.region_id << ',' << s.value_ms;
            if (named) out << ',' << series_labels_[s.series];
            out << '\n';
        }
    }

private:
    std::vector<Sample> samples_;
    std::vector<std::string> series_labels_;
};

/// Null when the run is untraced.
using ClockSampleTracePtr = std::shared_ptr<ClockSampleTrace>;

}  // namespace sim_core

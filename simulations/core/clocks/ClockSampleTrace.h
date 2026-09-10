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
 */
class ClockSampleTrace {
public:
    struct Sample {
        double time_ms;
        uint32_t region_id;
        double value_ms;
    };

    void Record(uint32_t region_id, double time_ms, double value_ms) {
        samples_.push_back({time_ms, region_id, value_ms});
    }

    bool empty() const { return samples_.empty(); }
    size_t size() const { return samples_.size(); }
    const std::vector<Sample>& samples() const { return samples_; }

    /// Writes every sample, in draw order, as "time_ms,region_id,value_ms".
    void ExportCsv(const std::filesystem::path& path) const {
        std::ofstream out(path);
        if (!out.is_open()) {
            throw std::runtime_error("Could not open clock sample trace file: " + path.string());
        }
        out << "time_ms,region_id,value_ms\n";
        out << std::setprecision(10);
        for (const auto& s : samples_) {
            out << s.time_ms << ',' << s.region_id << ',' << s.value_ms << '\n';
        }
    }

private:
    std::vector<Sample> samples_;
};

/// Null when the run is untraced.
using ClockSampleTracePtr = std::shared_ptr<ClockSampleTrace>;

}  // namespace sim_core

#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace sim_core {

/**
 * @brief Picks the Python interpreter to run the plotting script with.
 *
 * Matplotlib usually lives in the project venv, not in the system python3.
 * Whether a bare "python3" resolves to the venv depends on how the binary was
 * launched (from CLion with the venv configured, versus a plain shell), so the
 * venv is located explicitly: $VIRTUAL_ENV first, then a .venv directory near
 * the CWD or @p dir_path, and only then the "python3" fallback.
 */
inline std::filesystem::path ResolvePythonExecutable(const std::filesystem::path& dir_path = {}) {
    namespace fs = std::filesystem;

    const char* venv_env = std::getenv("VIRTUAL_ENV");
    if (venv_env != nullptr) {
        fs::path venv_py = fs::path(venv_env) / "bin" / "python3";
        if (fs::exists(venv_py)) return fs::absolute(venv_py);
        fs::path venv_py_plain = fs::path(venv_env) / "bin" / "python";
        if (fs::exists(venv_py_plain)) return fs::absolute(venv_py_plain);
    }

    std::vector<fs::path> candidate_venvs = {
        fs::path(".venv") / "bin" / "python3",
        fs::path("..") / ".venv" / "bin" / "python3",
        fs::path("../..") / ".venv" / "bin" / "python3",
    };
    if (!dir_path.empty()) {
        candidate_venvs.push_back(dir_path / ".venv" / "bin" / "python3");
        candidate_venvs.push_back(dir_path.parent_path() / ".venv" / "bin" / "python3");
        candidate_venvs.push_back(dir_path.parent_path().parent_path() / ".venv" / "bin" / "python3");
        candidate_venvs.push_back(dir_path.parent_path().parent_path().parent_path() / ".venv" / "bin" / "python3");
    }

    for (const auto& cand : candidate_venvs) {
        if (fs::exists(cand)) {
            return fs::absolute(cand);
        }
    }

    return "python3";
}

/// Relative location of the unified plotting script from the repository root.
inline constexpr const char* kPlotScriptRelPath = "simulations/core/scripts/plot_simulation.py";

/// Relative location of the per-region clock sample plotter, used by --plot-clock-samples.
inline constexpr const char* kClockSamplePlotScriptRelPath =
    "simulations/core/scripts/plot_clock_samples.py";

/// Relative location of the lock waiting-queue plotter, shared by both Family A simulators.
inline constexpr const char* kWaitingQueuePlotScriptRelPath =
    "simulations/core/scripts/plot_waiting_queue.py";

/**
 * @brief Locates a script under simulations/core/scripts regardless of the working directory.
 *
 * Batch runners are invoked from the repo root, from build/, and from a workload
 * directory, so the script is searched relative to the CWD, to a couple of parent
 * levels, and relative to @p hint_dir (typically the workload directory).
 * Falls back to the plain relative path if nothing matches.
 */
inline std::filesystem::path ResolveScript(const std::filesystem::path& rel,
                                           const std::filesystem::path& hint_dir = {}) {
    namespace fs = std::filesystem;

    std::vector<fs::path> candidates{
        rel,
        fs::path("..") / rel,
        fs::path("../..") / rel,
    };
    if (!hint_dir.empty()) {
        candidates.push_back(hint_dir / rel);
        candidates.push_back(hint_dir.parent_path() / rel);
        candidates.push_back(hint_dir.parent_path().parent_path() / rel);
        candidates.push_back(hint_dir.parent_path().parent_path().parent_path() / rel);
    }

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec)) {
            fs::path canonical = fs::canonical(c, ec);
            return ec ? c : canonical;
        }
    }
    return rel;
}

inline std::filesystem::path ResolvePlotScript(const std::filesystem::path& hint_dir = {}) {
    return ResolveScript(std::filesystem::path(kPlotScriptRelPath), hint_dir);
}

inline std::filesystem::path ResolveClockSamplePlotScript(const std::filesystem::path& hint_dir = {}) {
    return ResolveScript(std::filesystem::path(kClockSamplePlotScriptRelPath), hint_dir);
}

inline std::filesystem::path ResolveWaitingQueuePlotScript(const std::filesystem::path& hint_dir = {}) {
    return ResolveScript(std::filesystem::path(kWaitingQueuePlotScriptRelPath), hint_dir);
}

}  // namespace sim_core

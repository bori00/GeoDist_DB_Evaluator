#pragma once

#include <stdexcept>
#include <string>

/// Locking clause applied to every read.
enum class SelectMode {
    kNone,
    /// SELECT ... FOR KEY SHARE: the adjudicators also abort a transaction whose read keys were
    /// committed after its snapshot (DSQL paper §5.5).
    kForKeyShare,
    /// SELECT ... FOR UPDATE: as FOR KEY SHARE, and a commit also stamps the read keys, so
    /// concurrent readers of a key conflict with each other.
    kForUpdate,
};

/// Parses the workload's "select_mode": "none", "FOR_KEY_SHARE" or "FOR_UPDATE".
/// @throws std::runtime_error on any other value.
inline SelectMode ParseSelectMode(const std::string& mode) {
    if (mode == "none") return SelectMode::kNone;
    if (mode == "FOR_KEY_SHARE") return SelectMode::kForKeyShare;
    if (mode == "FOR_UPDATE") return SelectMode::kForUpdate;
    throw std::runtime_error("Unknown select_mode '" + mode + "'");
}

#pragma once

#include <cstdint>
#include <json/json.h>
#include <stdexcept>
#include <string>

namespace sim_core {

/// Where a category's transactions are stamped: a fixed region, or one drawn per transaction.
struct HomeRegion {
    uint32_t region_id{0};
    bool is_random{false};
};

/**
 * @brief Reads a category's home region from "home_region_id" (or the "home_region" alias).
 *
 * One field, two forms: an integer pins the category to that region, and the string "random"
 * draws a region per transaction.
 *
 * There is deliberately no second field saying the same thing. Workloads used to carry
 * "is_random_home_region": true next to a numeric id, no parser ever read it, and every
 * multi-region transaction silently ended up in region 0 -- which skewed both the clock each one
 * read and, through the early home-region write intent, which keys stayed locked longest. That
 * spelling is now rejected rather than ignored, so a stale workload fails loudly instead of
 * quietly simulating something nobody asked for.
 *
 * Shared by every simulator that has the field, so the two cannot drift apart again.
 */
inline HomeRegion ParseHomeRegion(const Json::Value& cat_val) {
    // Checked before the field itself, so a stale workload is told what to write rather than
    // what is missing.
    if (cat_val.isMember("is_random_home_region")) {
        throw std::runtime_error(
            "Field 'is_random_home_region' is not supported: write \"home_region_id\": \"random\" "
            "instead of pairing it with a numeric home region");
    }
    if (!cat_val.isMember("home_region_id") && !cat_val.isMember("home_region")) {
        throw std::runtime_error("Missing required field 'home_region_id' in category object");
    }

    const Json::Value& hr_val =
        cat_val.isMember("home_region_id") ? cat_val["home_region_id"] : cat_val["home_region"];

    HomeRegion home_region;
    if (hr_val.isIntegral() || hr_val.isUInt() || hr_val.isInt()) {
        home_region.region_id = hr_val.asUInt();
    } else if (hr_val.isString()) {
        std::string str_val = hr_val.asString();
        if (str_val == "random" || str_val == "RANDOM") {
            home_region.is_random = true;
        } else {
            throw std::runtime_error("Invalid string value for 'home_region_id': '" + str_val +
                                     "'. Expected an integer or 'random'");
        }
    } else {
        throw std::runtime_error(
            "Invalid type for 'home_region_id'. Expected an integer or the string 'random'");
    }
    return home_region;
}

}  // namespace sim_core

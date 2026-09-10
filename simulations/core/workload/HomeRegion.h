#pragma once

#include <cstdint>
#include <json/json.h>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulations/core/workload/Key.h"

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

/**
 * @brief Region a transaction over @p r_keys and @p w_keys is homed in, for workloads that do not
 *        name one: the region of its keys, or a random one if they span several.
 *
 * Draws from @p rng only when the transaction spans more than one region, so single-region
 * workloads consume the stream exactly as they did before home regions existed.
 */
inline uint32_t DeriveHomeRegion(const std::vector<Key>& r_keys, const std::vector<Key>& w_keys,
                                 uint32_t num_regions, std::mt19937& rng) {
    bool seen = false;
    uint32_t only_region = 0;
    for (const auto* keys : {&r_keys, &w_keys}) {
        for (const auto& k : *keys) {
            if (!seen) {
                seen = true;
                only_region = k.region;
            } else if (k.region != only_region) {
                if (num_regions == 0) return 0;
                return std::uniform_int_distribution<uint32_t>(0, num_regions - 1)(rng);
            }
        }
    }
    return seen ? only_region : 0;
}

}  // namespace sim_core

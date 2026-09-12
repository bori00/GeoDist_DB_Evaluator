#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Shared analytical retry-latency model for the attempt-record simulators
// (SSI, Sunstorm), plus the CSV writer for its results. DSQL used it too until
// it became a transaction-list simulator that measures latency directly.
//
// A transaction retries until it commits, so its overall latency is a geometric
// mixture over the attempt number: the failed attempts plus the successful one.
//
// SSI is the general form -- it retries up to M times inside the DB before
// returning a rejection to the client, and a client in a remote region pays a
// WAN round-trip per client attempt. Sunstorm is the M=1, R=1,
// wrtt=0 case, where the nested loop collapses to a plain geometric mixture.
// Verified bit-exact against the former DSQL implementation.

namespace sim_core {

class LatencyCalculator {
public:
    /// Latency metrics for one transaction category, derived from the modelled
    /// retry distribution rather than from measured samples.
    struct Result {
        std::size_t category_index{0};
        double avg_latency{0.0};
        double p25{0.0};
        double p50{0.0};
        double p75{0.0};
        double p90{0.0};
        double p99{0.0};
        double p100{0.0};
        bool is_saturated{false};
        std::vector<std::pair<double, double>> distribution;  ///< (latency_ms, probability)
    };

    /// Retry-model inputs for one category. Every field must be given
    /// explicitly: Sunstorm passes the degenerate values (1, 1, 0.0)
    /// rather than relying on defaults, so each call states the whole model.
    class Params {
    public:
        Params(double success_latency_ms,
               double abort_latency_ms,
               double abort_rate,
               std::size_t max_attempts_in_db,
               std::uint32_t num_regions,
               double wrtt_ms)
            : success_latency_ms(success_latency_ms),
              abort_latency_ms(abort_latency_ms),
              abort_rate(abort_rate),
              max_attempts_in_db(max_attempts_in_db),
              num_regions(num_regions),
              wrtt_ms(wrtt_ms) {}

        double success_latency_ms;      ///< Latency of one successful attempt.
        double abort_latency_ms;        ///< Latency of one aborted attempt.
        double abort_rate;              ///< First-attempt abort rate, in [0, 1].
        std::size_t max_attempts_in_db; ///< M: in-DB attempts before rejecting to the client.
        std::uint32_t num_regions;      ///< R: clients spread uniformly over R regions.
        double wrtt_ms;                 ///< WAN round-trip paid per client attempt by remote clients.
    };

    /// Retries are capped, so probability mass can survive the cap: the tail
    /// where the transaction never commits. It is parked at infinity and each
    /// percentile then lands wherever it falls, so p99 can be infinite while
    /// p50 is still finite.
    static constexpr double kMinProbabilityThreshold = 0.001;
    static constexpr std::size_t kMaxClientAttempts = 100;

    /// At or above this first-attempt abort rate the category is reported as
    /// saturated outright, without building a distribution.
    static constexpr double kSaturationAbortRate = 0.999;

    /**
     * @brief Computes the overall latency distribution for one category under retries.
     *
     * @param category_index Index of the category.
     * @param params         Retry-model inputs.
     * @param is_saturated   Forces the saturated result, for a workload the
     *                       simulator already classified as saturated.
     */
    static Result CalculateCategoryLatency(std::size_t category_index,
                                           const Params& params,
                                           bool is_saturated = false) {
        if (is_saturated || params.abort_rate >= kSaturationAbortRate) {
            return SaturatedResult(category_index);
        }

        const std::map<double, double> mixture = BuildMixture(params);

        double total_prob = 0.0;
        for (const auto& [value, prob] : mixture) {
            total_prob += prob;
        }
        if (total_prob < 1e-9) {
            return SaturatedResult(category_index);
        }

        std::vector<std::pair<double, double>> dist;
        dist.reserve(mixture.size());
        for (const auto& [value, prob] : mixture) {
            dist.emplace_back(value, prob / total_prob);
        }

        // An infinite atom makes the mean infinite regardless of its weight.
        bool has_inf = false;
        double avg = 0.0;
        for (const auto& [value, prob] : dist) {
            if (std::isinf(value)) {
                has_inf = true;
            } else {
                avg += value * prob;
            }
        }
        if (has_inf) {
            avg = std::numeric_limits<double>::infinity();
        }

        // Single pass over the ascending distribution, carrying the cursor
        // across successive boundaries.
        static const std::vector<double> kBoundaries = {0.25, 0.50, 0.75, 0.90, 0.99, 1.00};
        std::unordered_map<double, double> percentiles;
        double cum_prob = 0.0;
        std::size_t idx = 0;
        for (double boundary : kBoundaries) {
            while (idx < dist.size() - 1 && cum_prob + dist[idx].second < boundary - 1e-9) {
                cum_prob += dist[idx].second;
                idx++;
            }
            percentiles[boundary] = dist[idx].first;
        }

        Result result;
        result.category_index = category_index;
        result.avg_latency = avg;
        result.p25 = percentiles[0.25];
        result.p50 = percentiles[0.50];
        result.p75 = percentiles[0.75];
        result.p90 = percentiles[0.90];
        result.p99 = percentiles[0.99];
        result.p100 = percentiles[1.00];
        // Saturated when the median transaction never commits.
        result.is_saturated = has_inf && std::isinf(percentiles[0.50]);
        result.distribution = std::move(dist);
        return result;
    }

    /**
     * @brief Appends one row per category to the latency CSV, writing the header
     *        if the file is new or empty. Infinite fields are written as "inf".
     */
    static bool ExportLatenciesCsv(const std::string& csv_filepath,
                                   const std::string& workload_name,
                                   const std::vector<Result>& results) {
        if (!csv_filepath.empty()) {
            std::filesystem::path p(csv_filepath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        }

        bool needs_header = !std::filesystem::exists(csv_filepath) ||
                            std::filesystem::file_size(csv_filepath) == 0;
        std::ofstream file(csv_filepath, std::ios::app);
        if (!file.is_open()) {
            std::cerr << "Failed to open latencies CSV file for writing: " << csv_filepath << std::endl;
            return false;
        }

        if (needs_header) {
            file << "workload,txn_index,avg_latency,p25,p50,p75,p90,p99,p100\n";
        }

        // Finite rows keep the default ostream formatting the simulators have
        // always written; rows carrying an infinite field are written per field,
        // since the model can now leave p50 finite while p99 is infinite.
        for (const auto& r : results) {
            file << workload_name << "," << r.category_index << ",";
            if (r.is_saturated || std::isinf(r.avg_latency)) {
                file << Format(r.avg_latency) << "," << Format(r.p25) << ","
                     << Format(r.p50) << "," << Format(r.p75) << ","
                     << Format(r.p90) << "," << Format(r.p99) << ","
                     << Format(r.p100) << "\n";
            } else {
                file << r.avg_latency << "," << r.p25 << "," << r.p50 << ","
                     << r.p75 << "," << r.p90 << "," << r.p99 << ","
                     << r.p100 << "\n";
            }
        }

        file.close();
        return true;
    }

private:
    /// Every field infinite: the category never completes.
    static Result SaturatedResult(std::size_t category_index) {
        const double inf = std::numeric_limits<double>::infinity();
        Result r;
        r.category_index = category_index;
        r.avg_latency = r.p25 = r.p50 = r.p75 = r.p90 = r.p99 = r.p100 = inf;
        r.is_saturated = true;
        r.distribution = {{inf, 1.0}};
        return r;
    }

    /// Discrete latency distribution, keyed by latency so equal outcomes merge.
    /// Ordered, so iteration yields the values in ascending order.
    static std::map<double, double> BuildMixture(const Params& p) {
        const std::size_t M = (p.max_attempts_in_db > 0) ? p.max_attempts_in_db : 1;
        const std::uint32_t R = (p.num_regions > 0) ? p.num_regions : 1;
        const double p_local = 1.0 / static_cast<double>(R);
        const double p_remote = 1.0 - p_local;

        // Cost of exhausting all M in-DB attempts, and the chance of doing so.
        const double abort_lat_in_db_total = static_cast<double>(M) * p.abort_latency_ms;
        const double p_ext_abort = std::pow(p.abort_rate, static_cast<double>(M));

        std::map<double, double> mixture;
        double prob_reach_k = 1.0;
        std::size_t client_attempt = 1;

        while (prob_reach_k >= kMinProbabilityThreshold && client_attempt <= kMaxClientAttempts) {
            for (std::size_t m = 0; m < M; ++m) {
                // Succeed on in-DB attempt m+1 of this client attempt.
                const double prob_m_succ =
                    std::pow(p.abort_rate, static_cast<double>(m)) * (1.0 - p.abort_rate);
                const double prob_case = prob_reach_k * prob_m_succ;
                if (prob_case <= 0.0) continue;

                const double in_db_lat =
                    static_cast<double>(m) * p.abort_latency_ms + p.success_latency_ms;
                const double prior_attempts_lat =
                    static_cast<double>(client_attempt - 1) * abort_lat_in_db_total;

                mixture[prior_attempts_lat + in_db_lat] += prob_case * p_local;
                if (p_remote > 0.0) {
                    mixture[static_cast<double>(client_attempt) * p.wrtt_ms + prior_attempts_lat +
                            in_db_lat] += prob_case * p_remote;
                }
            }

            prob_reach_k *= p_ext_abort;
            client_attempt++;
        }

        // Mass left over once retries are capped: never commits.
        if (prob_reach_k >= kMinProbabilityThreshold) {
            mixture[std::numeric_limits<double>::infinity()] += prob_reach_k;
        }

        return mixture;
    }

    static std::string Format(double v) {
        return std::isinf(v) ? "inf" : std::to_string(v);
    }
};

/// Convenience aliases so call sites need not spell out the nested names.
using OverallLatencyResult = LatencyCalculator::Result;
using RetryLatencyParams = LatencyCalculator::Params;

}  // namespace sim_core

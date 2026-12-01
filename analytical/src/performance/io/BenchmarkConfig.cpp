//
// Created by bori on 6/29/26.
//

#include "BenchmarkConfig.h"
#include "WorkloadJsonReader.h"
#include <json/json.h>
#include <fstream>
#include <stdexcept>
#include <set>

namespace performance {

static std::string GetParentDirectory(const std::string& path) {
    size_t last_slash = path.find_last_of("/\\");
    if (last_slash == std::string::npos) {
        return "";
    }
    return path.substr(0, last_slash + 1);
}

BenchmarkConfig BenchmarkConfig::ReadConfig(const std::string& filepath) {
    std::ifstream file(filepath, std::ifstream::binary);
    if (!file.is_open()) {
        file.clear();
        file.open("../" + filepath, std::ifstream::binary);
    }
    if (!file.is_open()) {
        throw std::runtime_error("Could not open benchmark config file: " + filepath);
    }

    Json::Value root;
    file >> root;
    file.close();

    if (!root.isObject()) {
        throw std::invalid_argument("BenchmarkConfig must be a JSON object");
    }

    BenchmarkConfig config;

    // Parse environment config if present
    if (root.isMember("environment")) {
        config.environment_ = Environment::FromJson(root["environment"]);
    }

    // Parse output filepaths if present
    if (root.isMember("latency_output_filepath")) {
        config.latency_output_filepath_ = root["latency_output_filepath"].asString();
    } else if (root.isMember("output_latency_csv")) {
        config.latency_output_filepath_ = root["output_latency_csv"].asString();
    }

    if (root.isMember("conflict_output_filepath")) {
        config.conflict_output_filepath_ = root["conflict_output_filepath"].asString();
    } else if (root.isMember("output_conflict_csv")) {
        config.conflict_output_filepath_ = root["output_conflict_csv"].asString();
    }

    if (root.isMember("abort_output_filepath")) {
        config.abort_output_filepath_ = root["abort_output_filepath"].asString();
    } else if (root.isMember("output_abort_csv")) {
        config.abort_output_filepath_ = root["output_abort_csv"].asString();
    } else if (root.isMember("output_abort_probability_csv")) {
        config.abort_output_filepath_ = root["output_abort_probability_csv"].asString();
    }

    if (root.isMember("latency_phases_output_filepath")) {
        config.latency_phases_output_filepath_ = root["latency_phases_output_filepath"].asString();
    } else if (root.isMember("output_latency_phases_csv")) {
        config.latency_phases_output_filepath_ = root["output_latency_phases_csv"].asString();
    }

    std::string parent_dir = GetParentDirectory(filepath);

    // Resolve relative output filepaths against parent_dir
    if (!parent_dir.empty()) {
        if (!config.latency_output_filepath_.empty() && config.latency_output_filepath_[0] != '/') {
            config.latency_output_filepath_ = parent_dir + config.latency_output_filepath_;
        }
        if (!config.conflict_output_filepath_.empty() && config.conflict_output_filepath_[0] != '/') {
            config.conflict_output_filepath_ = parent_dir + config.conflict_output_filepath_;
        }
        if (!config.abort_output_filepath_.empty() && config.abort_output_filepath_[0] != '/') {
            config.abort_output_filepath_ = parent_dir + config.abort_output_filepath_;
        }
        if (!config.latency_phases_output_filepath_.empty() && config.latency_phases_output_filepath_[0] != '/') {
            config.latency_phases_output_filepath_ = parent_dir + config.latency_phases_output_filepath_;
        }
    }

    // Parse workload filepaths
    if (root.isMember("workload_filepaths")) {
        if (!root["workload_filepaths"].isArray()) {
            throw std::invalid_argument("workload_filepaths must be an array");
        }
        for (const auto& path_val : root["workload_filepaths"]) {
            if (!path_val.isString()) {
                throw std::invalid_argument("workload filepath must be a string");
            }
            std::string rel_path = path_val.asString();
            std::string resolved_path = parent_dir + rel_path;
            
            auto workload = WorkloadJsonReader::ReadWorkload(resolved_path);
            config.workloads_.push_back(workload);
        }
    }

    // Parse models list
    if (root.isMember("models")) {
        if (!root["models"].isArray()) {
            throw std::invalid_argument("models must be an array");
        }
        static const std::set<std::string> kSupportedModels = {
            "DSQL",
            "SpannerNetworkingOnly",
            "SpannerWithCC",
            "SingleRegionAuroraDB",
            "SingleRegionAuroraDBWithInternalRetry",
            "SingleRegionSpanner",
            "Sunstorm",
            "CockroachNetworkingOnly",
            "CockroachWithCC"
        };
        for (const auto& model_val : root["models"]) {
            if (!model_val.isString()) {
                throw std::invalid_argument("model name must be a string");
            }
            std::string model_name = model_val.asString();
            if (kSupportedModels.find(model_name) == kSupportedModels.end()) {
                throw std::invalid_argument("Unsupported model name: " + model_name);
            }
            config.models_.push_back(std::move(model_name));
        }
    }

    return config;
}

} // namespace performance

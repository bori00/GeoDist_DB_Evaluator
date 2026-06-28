//
// Created by bori on 6/28/26.
//

#include "WorkloadJsonReader.h"
#include <json/json.h>
#include <fstream>
#include <stdexcept>

namespace performance {

std::shared_ptr<Workload> WorkloadJsonReader::ReadWorkload(const std::string& filepath) {
    std::ifstream file(filepath, std::ifstream::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Could not open workload json file: " + filepath);
    }

    Json::Value root;
    file >> root;

    return std::make_shared<Workload>(Workload::FromJson(root));
}

} // namespace performance

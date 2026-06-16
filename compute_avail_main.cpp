//
// Created by bori on 6/10/26.
//

#include <iostream>
#include <fstream>
#include <json/json.h>
#include <boost/math/distributions/binomial.hpp>
#include <boost/math/distributions/poisson.hpp>

#include "AbstractAvailabilityEvaluator.h"
#include "IndependentNodesRandomDataPlacementAvailabilityEvaluator.h"

using namespace std;



int main() {
    std::cout << "This main will be used for comparing the availability of different architectures.;" << std::endl;

    const std::string env_filename = "environment_constants.json";
    std::ifstream env_file(env_filename, std::ifstream::binary);
    if (!env_file.is_open()) {
        std::cerr << "Error: Could not open file '" << env_filename << "'. Check your working directory!\n";
        return 1;
    }
    Json::Value env_json;
    env_file >> env_json;

    double EBS_fail_event_rate_years = env_json["EBS_fail_event_rate_years"].asDouble();
    double MTTR_years = env_json["MTTR_years"].asDouble();
    double EC2_availability = env_json["EC2_availability"].asDouble();

    reliability::IndependentNodesEnvironment env(EBS_fail_event_rate_years, MTTR_years);
    std::unique_ptr<reliability::AbstractAvailabilityEvaluator> availability_evaluator = std::make_unique<reliability::IndependentNodesRandomDataPlacementAvailabilityEvaluator>(env);

    std::cout << "Availability evaluator initialized." << std::endl;
    return 0;
}
//
// Created by bori on 6/10/26.
//

#include <iostream>
#include <fstream>
#include <json/json.h>
#include <boost/math/distributions/binomial.hpp>
#include <boost/math/distributions/poisson.hpp>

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

    std::cout << env_json["EC2_Availability"] << std::endl;


    // 1. Poisson Distribution
    // Mean (lambda) = 3.0
    boost::math::poisson my_poisson(3.0);

    // Calculate PMF at k = 2
    double poisson_pmf = boost::math::pdf(my_poisson, 2);
    std::cout << "Poisson PMF at k=2: " << poisson_pmf << "\n";
}
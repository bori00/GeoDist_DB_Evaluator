#include <filesystem>
#include <iostream>
#include "DSQLWorkload.h"

namespace fs = std::filesystem;

int main(int argc, char* argv[]) {
    std::cout << "DSQL Batch Evaluator Initialized." << std::endl;
    if (argc > 1) {
        std::string workload_path = argv[1];
        try {
            DSQLWorkload wl = DSQLWorkload::LoadFromJsonFile(workload_path);
            std::cout << "Loaded DSQL workload: " << wl.name
                      << " with " << wl.categories.size() << " categories." << std::endl;
        } catch (const std::exception& ex) {
            std::cerr << "Error loading workload file " << workload_path << ": " << ex.what() << std::endl;
            return 1;
        }
    }
    return 0;
}

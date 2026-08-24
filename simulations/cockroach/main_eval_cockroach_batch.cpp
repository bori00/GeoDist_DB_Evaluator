#include <stdexcept>

#include "LockUtilisationCalculator.h"
#include "SimulationResult.h"
#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"

namespace fs = std::filesystem;

int main(int argc, char* argv[]) {
    // Cockroach needs a clock-error distribution, read once from config.json in
    // the workload directory and threaded into every Workload construction.
    fs::path workload_dir = sim_core::ResolveWorkloadDir(
        argc > 1 ? argv[1] : "", {"", "cockroach_simulation", ".."});
    fs::path config_json_path = workload_dir / "config.json";
    if (!fs::exists(config_json_path)) {
        std::cerr << "Error: config.json file not found in workload directory: "
                  << workload_dir.string() << "\n";
        return 1;
    }
    std::vector<ClockErrorPattern> folder_clock_errors =
        Workload::LoadClockErrorDistributionFromConfigFile(config_json_path.string());
    std::cout << "Loaded clock error distribution from config.json\n";

    const sim_core::FamilyANaming naming{
        /*label=*/"CockroachDB",
        /*plot_title_prefix=*/"CockroachDB Simulation Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kStem,
        /*search_prefixes=*/{"", "cockroach_simulation", ".."},
        /*default_workload_dir=*/"",
    };
    return sim_core::RunFamilyABatch<Workload, Simulator, LockUtilisationCalculator>(
        argc, argv, naming,
        [&](const fs::path& p) {
            return Workload::LoadFromJsonFile(p.string(), 42, folder_clock_errors);
        });
}

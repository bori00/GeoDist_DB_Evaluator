#include <filesystem>

#include "LockUtilisationCalculator.h"
#include "SimulationResult.h"
#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"
#include "simulations/core/clocks/Environment.h"

int main(int argc, char* argv[]) {
    const sim_core::FamilyANaming naming{
        /*label=*/"CockroachDB",
        /*plot_title_prefix=*/"CockroachDB Simulation Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kStem,
        /*search_prefixes=*/{"", "cockroach_simulation", ".."},
        /*default_workload_dir=*/"",
        // Cockroach reads its clock error distribution and max clock offset from the environment.
        /*requires_environment=*/true,
        /*clock_sample_label=*/"Clock error (ms)",
    };
    return sim_core::RunFamilyABatch<Workload, Simulator, LockUtilisationCalculator>(
        argc, argv, naming,
        [](const std::filesystem::path& p, const sim_core::Environment& env, uint32_t seed) {
            return Workload::LoadFromJsonFile(p.string(), env, seed);
        });
}

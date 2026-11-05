#include <filesystem>

#include "LockUtilisationCalculator.h"
#include "SimulationResult.h"
#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"
#include "simulations/core/clocks/Environment.h"

int main(int argc, char* argv[]) {
    const sim_core::FamilyANaming naming{
        /*label=*/"Spanner (2PL)",
        /*plot_title_prefix=*/"Performance Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kFilename,
        /*search_prefixes=*/{"", "2pl_simulator", std::filesystem::path("..") / "2pl_simulator", ".."},
        /*default_workload_dir=*/"batch_workloads_no_retry",
        // Spanner's commit-wait is driven by TrueTime, so the run's clock settings are mandatory.
        /*requires_environment=*/true,
        /*clock_sample_label=*/"TrueTime uncertainty epsilon (ms)",
    };
    return sim_core::RunFamilyABatch<Workload, Simulator, LockUtilisationCalculator>(
        argc, argv, naming,
        [](const std::filesystem::path& p, const sim_core::Environment& env, uint32_t seed) {
            return Workload::LoadFromJsonFile(p.string(), env, seed);
        });
}

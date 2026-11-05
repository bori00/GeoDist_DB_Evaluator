#include <filesystem>

#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"
#include "simulations/core/clocks/Environment.h"
#include "simulations/core/lock/LockUtilisationCalculator.h"

int main(int argc, char* argv[]) {
    const sim_core::FamilyANaming naming{
        /*label=*/"DSQL",
        /*plot_title_prefix=*/"DSQL Simulation Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kStem,
        /*search_prefixes=*/{"", ".."},
        /*default_workload_dir=*/"",
        // DSQL stamps and waits on its clock, so every run needs one.
        /*requires_environment=*/true,
        // Unused: DSQL's trace names its two series, and each panel takes its series' label.
        /*clock_sample_label=*/"Clock sample (ms)",
    };
    return sim_core::RunFamilyABatch<Workload, Simulator,
                                     sim_core::NoLockUtilisationCalculator<Workload>>(
        argc, argv, naming,
        [](const std::filesystem::path& p, const sim_core::Environment& env, uint32_t seed) {
            return Workload::LoadFromJsonFile(p.string(), env, seed);
        });
}

#include <filesystem>

#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"
#include "simulations/core/clocks/Environment.h"
#include "simulations/core/lock/LockUtilisationCalculator.h"

int main(int argc, char* argv[]) {
    const sim_core::FamilyANaming naming{
        /*label=*/"SSI",
        /*plot_title_prefix=*/"SSI Simulation Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kFilename,
        /*search_prefixes=*/{"", ".."},
        /*default_workload_dir=*/"",
        // SSI reads no clock, so a run needs no environment.
        /*requires_environment=*/false,
        /*clock_sample_label=*/"Clock sample (ms)",
        // The names SSI's tracked results have always had.
        /*abort_results_csv=*/"abort_results.csv",
        /*status_results_csv=*/"status_results.csv",
        /*plot_data_suffix=*/"_plot_data.csv",
        /*plots_in_results_dir=*/true,
    };
    return sim_core::RunFamilyABatch<Workload, Simulator,
                                     sim_core::NoLockUtilisationCalculator<Workload>>(
        argc, argv, naming,
        [](const std::filesystem::path& p, const sim_core::Environment&, uint32_t seed) {
            return Workload::LoadFromJsonFile(p.string(), seed);
        });
}

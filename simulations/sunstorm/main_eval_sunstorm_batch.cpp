#include <filesystem>

#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyABatchRunner.h"
#include "simulations/core/clocks/Environment.h"
#include "simulations/core/lock/LockUtilisationCalculator.h"

int main(int argc, char* argv[]) {
    const sim_core::FamilyANaming naming{
        /*label=*/"Sunstorm",
        /*plot_title_prefix=*/"Sunstorm Simulation Analysis",
        /*name_style=*/sim_core::WorkloadNameStyle::kFilename,
        /*search_prefixes=*/{"", ".."},
        /*default_workload_dir=*/"",
        // Sunstorm reads no clock, so a run needs no environment.
        /*requires_environment=*/false,
        /*clock_sample_label=*/"Clock sample (ms)",
        // The names Sunstorm's tracked results have always had.
        /*abort_results_csv=*/"sunstorm_simulation_abort_rates.csv",
        /*status_results_csv=*/"sunstorm_simulation_status.csv",
        /*plot_data_suffix=*/"_plot.csv",
        /*plots_in_results_dir=*/true,
    };
    return sim_core::RunFamilyABatch<Workload, Simulator,
                                     sim_core::LockUtilisationCalculator<Workload>>(
        argc, argv, naming,
        [](const std::filesystem::path& p, const sim_core::Environment&, uint32_t seed) {
            return Workload::LoadFromJsonFile(p.string(), seed);
        });
}

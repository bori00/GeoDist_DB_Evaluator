#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyBBatchRunner.h"

int main(int argc, char* argv[]) {
    const sim_core::BatchNaming naming{
        /*label=*/"DSQL",
        /*protocol=*/"DSQL",
        /*abort_results_csv=*/"abort_results.csv",
        /*status_results_csv=*/"status_results.csv",
        /*latency_results_csv=*/"latency_results.csv",
        /*plot_data_suffix=*/"_plot_data.csv",
        /*requires_environment=*/true,
    };
    return sim_core::RunFamilyBBatch<Workload, Simulator>(
        argc, argv, naming,
        // The runner has already rejected a run without --environment.
        [](const std::filesystem::path& p, const std::optional<sim_core::Environment>& env) {
            return Workload::LoadFromJsonFile(p.string(), *env);
        });
}

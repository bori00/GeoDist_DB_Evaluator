#include "Simulator.h"
#include "Workload.h"
#include "sim_core/batch/FamilyBBatchRunner.h"

int main(int argc, char* argv[]) {
    const sim_core::BatchNaming naming{
        /*label=*/"Sunstorm",
        /*protocol=*/"SunStorm",
        /*abort_results_csv=*/"sunstorm_simulation_abort_rates.csv",
        /*status_results_csv=*/"sunstorm_simulation_status.csv",
        /*latency_results_csv=*/"latency_results.csv",
        /*plot_data_suffix=*/"_plot.csv",
    };
    return sim_core::RunFamilyBBatch<Workload, SunstormSimulator>(argc, argv, naming);
}

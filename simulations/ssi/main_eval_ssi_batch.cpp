#include "Simulator.h"
#include "Workload.h"
#include "simulations/core/batch/FamilyBBatchRunner.h"

int main(int argc, char* argv[]) {
    const sim_core::BatchNaming naming{
        /*label=*/"SSI",
        /*protocol=*/"SSI",
        /*abort_results_csv=*/"abort_results.csv",
        /*status_results_csv=*/"status_results.csv",
        /*latency_results_csv=*/"latency_results.csv",
        /*plot_data_suffix=*/"_plot_data.csv",
    };
    return sim_core::RunFamilyBBatch<Workload, Simulator>(argc, argv, naming);
}

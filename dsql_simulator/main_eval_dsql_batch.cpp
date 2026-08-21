#include "DSQLSimulator.h"
#include "DSQLWorkload.h"
#include "sim_core/batch/FamilyBBatchRunner.h"

int main(int argc, char* argv[]) {
    const sim_core::BatchNaming naming{
        /*label=*/"DSQL",
        /*protocol=*/"DSQL",
        /*abort_results_csv=*/"abort_results.csv",
        /*status_results_csv=*/"status_results.csv",
        /*latency_results_csv=*/"latency_results.csv",
        /*plot_data_suffix=*/"_plot_data.csv",
    };
    return sim_core::RunFamilyBBatch<DSQLWorkload, DSQLSimulator>(argc, argv, naming);
}

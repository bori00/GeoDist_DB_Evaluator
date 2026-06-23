//
// Created by bori on 6/16/26.
//

#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <iomanip>
#include <chrono>
#include <format>

#include "Environment.h"
#include "PlacementStrategy.h"
#include "DataUsage.h"
#include "AvailabilityCalculator.h"
#include "DurabilityCalculator.h"
#include "MTTRSuccessProbEvaluatorFactory.h"
#include "DepNodesRandomPlacementMTTRSuccessProbEvaluator.h"

using namespace reliability;
using namespace data_placement;

struct Result {
    std::string env_type;
    std::string placement_name;
    int replicas;
    double availability_sync;
    double availability_quorum;
    double durability_sync;
    double durability_quorum;
};

struct TimeResult {
    std::string env_type;
    std::string placement_name;
    int replicas;
    double availability_sync_time_ms;
    double availability_quorum_time_ms;
    double durability_sync_time_ms;
    double durability_quorum_time_ms;
    double total_time_ms;
};

void run_evaluation(std::vector<Result>& results, std::vector<TimeResult>& time_results,
                    const AbstractEnvironment& env, const std::string& env_label, 
                    PlacementType p_type, const PlacementStrategy& strategy, const std::string& p_label) {
    
    auto start_total = std::chrono::high_resolution_clock::now();

    AvailabilityCalculator avail_calc(env, p_type);
    DurabilityCalculator dur_calc(env, p_type);

    DataUsage sync = DataUsage::Sync();
    // Quorum is floor(N/2) + 1 for both R and W
    int N = strategy.GetReplicasPerShardCount();
    int Q = N / 2 + 1;
    DataUsage quorum = DataUsage::Quorum(Q, Q);

    auto start_avail_sync = std::chrono::high_resolution_clock::now();
    double avail_sync = avail_calc.Calculate(strategy, sync);
    auto end_avail_sync = std::chrono::high_resolution_clock::now();
    double t_avail_sync = std::chrono::duration<double, std::milli>(end_avail_sync - start_avail_sync).count();

    auto start_avail_quorum = std::chrono::high_resolution_clock::now();
    double avail_quorum = avail_calc.Calculate(strategy, quorum);
    auto end_avail_quorum = std::chrono::high_resolution_clock::now();
    double t_avail_quorum = std::chrono::duration<double, std::milli>(end_avail_quorum - start_avail_quorum).count();

    auto start_dur_sync = std::chrono::high_resolution_clock::now();
    double dur_sync = dur_calc.Calculate(strategy, sync);
    auto end_dur_sync = std::chrono::high_resolution_clock::now();
    double t_dur_sync = std::chrono::duration<double, std::milli>(end_dur_sync - start_dur_sync).count();

    auto start_dur_quorum = std::chrono::high_resolution_clock::now();
    double dur_quorum = dur_calc.Calculate(strategy, quorum);
    auto end_dur_quorum = std::chrono::high_resolution_clock::now();
    double t_dur_quorum = std::chrono::duration<double, std::milli>(end_dur_quorum - start_dur_quorum).count();

    auto end_total = std::chrono::high_resolution_clock::now();
    double t_total = std::chrono::duration<double, std::milli>(end_total - start_total).count();

    results.push_back({
        env_label,
        p_label,
        N,
        avail_sync,
        avail_quorum,
        dur_sync,
        dur_quorum
    });

    time_results.push_back({
        env_label,
        p_label,
        N,
        t_avail_sync,
        t_avail_quorum,
        t_dur_sync,
        t_dur_quorum,
        t_total
    });
}

int main() {
    // 1. Environment Constants
    double transient_failure_rate = 0.002;
    double mttr = 0.0011;
    double az_failure_rate = 0.01;
    double mttr_az = 0.002;
    double region_failure_rate = 0.001;
    double mttr_region = 0.005;

    DepNodesEnvironment dep_env(transient_failure_rate, mttr, 
                                az_failure_rate, mttr_az, 
                                region_failure_rate, mttr_region);

    DepNodesRandomPlacementMTTRSuccessProbEvaluator helper(dep_env);
    double p_marginal = helper.GetProbMarginalNodeFailureWithinMTTR();
    double indep_failure_rate = -std::log(1.0 - p_marginal) / mttr;
    IndepNodesEnvironment indep_env(indep_failure_rate, mttr);

    // 2. System Configuration
    int region_count = 5;
    int az_per_region = 3;
    int total_nodes = 30;
    int shard_count = 90;
    bool shards_share_devices = true;

    std::vector<Result> results;
    std::vector<TimeResult> time_results;

    // 3. Define and Run Scenarios
    for (int reps : {3, 5, 10}) {
        // A. Independent Random
        RandomPlacementStrategy indep_rand(region_count, az_per_region, total_nodes, shard_count, reps, shards_share_devices);
        run_evaluation(results, time_results, indep_env, "Independent", PlacementType::Random, indep_rand, "Random");

        // B. Dependent Random
        RandomPlacementStrategy dep_rand(region_count, az_per_region, total_nodes, shard_count, reps, shards_share_devices);
        run_evaluation(results, time_results, dep_env, "Dependent", PlacementType::Random, dep_rand, "Random");

        // C. Dependent Single Region
        std::vector<int> shards_per_region(region_count, shard_count / region_count);
        RegionPlacementStrategy dep_single(region_count, az_per_region, total_nodes, shard_count, reps, reps, shards_per_region);
        run_evaluation(results, time_results, dep_env, "Dependent", PlacementType::SingleRegion, dep_single, "SingleRegion");

        // D. Dependent Multi Region
        int home_regions = (reps == 3) ? 2 : 3;
        MultiRegionsPlacementStrategy dep_multi(region_count, az_per_region, total_nodes, shard_count, reps, home_regions);
        std::string multi_label = "MultiRegion_" + std::to_string(home_regions);
        run_evaluation(results, time_results, dep_env, "Dependent", PlacementType::MultiRegions, dep_multi, multi_label);
    }

    // 4. Output to CSV
    std::string filename = std::format("../evaluation_results_{}r_{}n_{}sh.csv", region_count, total_nodes, shard_count);
    std::ofstream csv_file(filename);
    csv_file << "Env,Placement,Replicas,Avail_Sync,Avail_Quorum,Dur_Sync,Dur_Quorum\n";
    for (const auto& r : results) {
        csv_file << r.env_type << "," << r.placement_name << "," << r.replicas << ","
                 << std::fixed << std::setprecision(12) << r.availability_sync << ","
                 << r.availability_quorum << ","
                 << r.durability_sync << ","
                 << r.durability_quorum << "\n";
    }
    csv_file.close();

    std::string times_filename = std::format("../evaluation_times_{}r_{}n_{}sh.csv", region_count, total_nodes, shard_count);
    std::ofstream times_csv_file(times_filename);
    times_csv_file << "Env,Placement,Replicas,Avail_Sync_Time_ms,Avail_Quorum_Time_ms,Dur_Sync_Time_ms,Dur_Quorum_Time_ms,Total_Time_ms\n";
    for (const auto& t : time_results) {
        times_csv_file << t.env_type << "," << t.placement_name << "," << t.replicas << ","
                       << std::fixed << std::setprecision(6) << t.availability_sync_time_ms << ","
                       << t.availability_quorum_time_ms << ","
                       << t.durability_sync_time_ms << ","
                       << t.durability_quorum_time_ms << ","
                       << t.total_time_ms << "\n";
    }
    times_csv_file.close();

    std::cout << "Evaluation complete. Results written to " << filename << " and " << times_filename << std::endl;

    return 0;
}

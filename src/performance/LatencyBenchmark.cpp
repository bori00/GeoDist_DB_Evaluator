#include "LatencyBenchmark.h"
#include "BenchmarkConfig.h"
#include "DSQLLatencyAndAbortEstimator.h"
#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include "SpannerWithCCLatencyAndAbortEstimator.h"
#include "SingleRegionAuroraDBLatencyAndAbortEstimator.h"
#include "SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h"
#include "SingleRegionSpannerLatencyAndAbortEstimator.h"
#include "SunstormLatencyAndAbortEstimator.h"
#include "CockroachNetworkingOnlyLatencyAndAbortEstimator.h"
#include "CockroachWithCCLatencyAndAbortEstimator.h"
#include <iostream>
#include <cstdlib>
#include <chrono>

namespace performance {

LatencyBenchmark::LatencyBenchmark(const BenchmarkConfig& config)
    : environment_(config.GetEnvironment()) {
    for (const auto& wl : config.GetWorkloads()) {
        AddWorkload(wl);
    }
    for (const auto& model_name : config.GetModels()) {
        const auto env = environment_;
        if (model_name == "DSQL") {
            AddModel("DSQL", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<DSQLLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "SpannerNetworkingOnly") {
            AddModel("SpannerNetworkingOnly", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SpannerNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "SpannerWithCC") {
            AddModel("SpannerWithCC", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SpannerWithCCLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "SingleRegionAuroraDB") {
            AddModel("SingleRegionAuroraDB", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SingleRegionAuroraDBLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "SingleRegionAuroraDBWithInternalRetry") {
            AddModel("SingleRegionAuroraDBWithInternalRetry", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator>(std::move(db_size), workload, 3, env);
            });
        } else if (model_name == "SingleRegionSpanner") {
            AddModel("SingleRegionSpanner", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SingleRegionSpannerLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "Sunstorm") {
            AddModel("Sunstorm", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SunstormLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "CockroachNetworkingOnly") {
            AddModel("CockroachNetworkingOnly", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<CockroachNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload, env);
            });
        } else if (model_name == "CockroachWithCC") {
            AddModel("CockroachWithCC", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<CockroachWithCCLatencyAndAbortEstimator>(std::move(db_size), workload, cockroach_config::kHLCRelativeErrorPatterns, cockroach_config::kUncertaintyWindowMs, env);
            });
        }
    }
}

void LatencyBenchmark::AddWorkload(std::shared_ptr<const BenchmarkWorkload> workload) {
    workloads_.push_back(std::move(workload));
}

void LatencyBenchmark::AddWorkload(const std::string& name, std::shared_ptr<const Workload> workload, std::shared_ptr<const DBSize> db_size) {
    workloads_.push_back(std::make_shared<const BenchmarkWorkload>(BenchmarkWorkload{name, std::move(workload), std::move(db_size)}));
}

void LatencyBenchmark::AddModel(const std::string& name, EstimatorCreator creator) {
    models_.push_back({name, creator});
}

void LatencyBenchmark::AddDefaultModels() {
    const auto env = environment_;
    AddModel("DSQL", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<DSQLLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("SpannerNetworkingOnly", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SpannerNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("SpannerWithCC", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SpannerWithCCLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("SingleRegionAuroraDB", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SingleRegionAuroraDBLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("SingleRegionAuroraDBWithInternalRetry", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator>(std::move(db_size), workload, 3, env);
    });
    AddModel("SingleRegionSpanner", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SingleRegionSpannerLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("Sunstorm", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SunstormLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("CockroachNetworkingOnly", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<CockroachNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload, env);
    });
    AddModel("CockroachWithCC", [env](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<CockroachWithCCLatencyAndAbortEstimator>(std::move(db_size), workload, cockroach_config::kHLCRelativeErrorPatterns, cockroach_config::kUncertaintyWindowMs, env);
    });
}

std::vector<BenchmarkResult> LatencyBenchmark::Run() const {
    std::vector<BenchmarkResult> results;
    size_t evaluated_count = 0;
    for (const auto& b_workload : workloads_) {
        if (!b_workload || !b_workload->db_size || !b_workload->workload) continue;
        std::vector<std::pair<std::string, long long>> model_durations;
        for (const auto& model_pair : models_) {
            const auto& model_name = model_pair.first;
            const auto& creator = model_pair.second;
            
            try {
                auto start_time = std::chrono::high_resolution_clock::now();
                auto estimator = creator(b_workload->db_size, *b_workload->workload);
                auto success_lats = estimator->GetSuccessLatencyForTransactionTypes();
                auto abort_lats = estimator->GetAbortLatencyForTransactionTypes();
                auto overall_lats = estimator->GetOverallLatencyForTransactionTypes();
                auto abort_rates = estimator->GetAbortRateForTransactionTypes();
                
                results.push_back({
                    b_workload,
                    model_name,
                    success_lats,
                    abort_lats,
                    overall_lats,
                    abort_rates
                });
                auto end_time = std::chrono::high_resolution_clock::now();
                auto duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();
                model_durations.push_back({model_name, duration_ms});
            } catch (const std::exception& e) {
                std::cerr << "Error running model '" << model_name << "' on workload '" << b_workload->name << "': " << e.what() << "\n";
                std::exit(1);
            } catch (...) {
                std::cerr << "Unknown error running model '" << model_name << "' on workload '" << b_workload->name << "'\n";
                std::exit(1);
            }
        }
        evaluated_count++;
        std::cout << "Evaluated workload " << evaluated_count << "/" << workloads_.size() << ": " << b_workload->name << std::endl;
        for (const auto& md : model_durations) {
            std::cout << "  - Model '" << md.first << "' took " << md.second << " ms" << std::endl;
        }
    }
    return results;
}

std::vector<ConflictBenchmarkResult> LatencyBenchmark::RunConflictEvaluation() const {
    std::vector<ConflictBenchmarkResult> results;
    for (const auto& b_workload : workloads_) {
        if (!b_workload || !b_workload->db_size || !b_workload->workload) continue;
        const auto& txn_types = b_workload->workload->kTxnTypes;
        size_t n = txn_types.size();
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                try {
                    ConflictProbability cp;
                    if (b_workload->workload->kInjectedConflictMatrix.has_value()) {
                        cp = (*b_workload->workload->kInjectedConflictMatrix)[i][j];
                    } else {
                        cp = ConflictProbEvaluator::Evaluate(
                            *txn_types[i].kTxnType.kTxnDataAccessPattern,
                            *txn_types[j].kTxnType.kTxnDataAccessPattern,
                            *b_workload->db_size
                        );
                    }
                    results.push_back({
                        b_workload,
                        i,
                        j,
                        cp
                    });
                } catch (const std::exception& e) {
                    std::cerr << "Error evaluating conflict between txn index " << i << " and " << j << " on workload '" << b_workload->name << "': " << e.what() << "\n";
                    std::exit(1);
                } catch (...) {
                    std::cerr << "Unknown error evaluating conflict between txn index " << i << " and " << j << " on workload '" << b_workload->name << "'\n";
                    std::exit(1);
                }
            }
        }
    }
    return results;
}

std::vector<PhaseBenchmarkResult> LatencyBenchmark::RunPhaseEvaluation() const {
    std::vector<PhaseBenchmarkResult> results;
    for (const auto& b_workload : workloads_) {
        if (!b_workload || !b_workload->db_size || !b_workload->workload) continue;
        for (const auto& model_pair : models_) {
            const std::string& model_name = model_pair.first;
            const auto& creator = model_pair.second;

            auto estimator = creator(b_workload->db_size, *b_workload->workload);
            std::vector<std::vector<double>> phase_latencies;
            phase_latencies.reserve(b_workload->workload->kTxnTypes.size());
            for (const auto& txn_type_data : b_workload->workload->kTxnTypes) {
                phase_latencies.push_back(estimator->GetPhaseLatenciesForTxn(txn_type_data.kTxnType));
            }
            results.push_back(PhaseBenchmarkResult{
                b_workload,
                model_name,
                std::move(phase_latencies)
            });
        }
    }
    return results;
}

} // namespace performance

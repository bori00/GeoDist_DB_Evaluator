//
// Created by bori on 6/29/26.
//

#include "LatencyBenchmark.h"
#include "BenchmarkConfig.h"
#include "DSQLLatencyAndAbortEstimator.h"
#include "SpannerNetworkingOnlyLatencyAndAbortEstimator.h"
#include "SpannerWithStallTimeLatencyAndAbortEstimator.h"

namespace performance {

LatencyBenchmark::LatencyBenchmark(const BenchmarkConfig& config) {
    for (const auto& wl : config.GetWorkloads()) {
        AddWorkload(wl);
    }
    for (const auto& model_name : config.GetModels()) {
        if (model_name == "DSQL") {
            AddModel("DSQL", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<DSQLLatencyAndAbortEstimator>(std::move(db_size), workload);
            });
        } else if (model_name == "SpannerNetworkingOnly") {
            AddModel("SpannerNetworkingOnly", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SpannerNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload);
            });
        } else if (model_name == "SpannerWithStallTime") {
            AddModel("SpannerWithStallTime", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
                return std::make_shared<SpannerWithStallTimeLatencyAndAbortEstimator>(std::move(db_size), workload);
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
    AddModel("DSQL", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<DSQLLatencyAndAbortEstimator>(std::move(db_size), workload);
    });
    AddModel("SpannerNetworkingOnly", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SpannerNetworkingOnlyLatencyAndAbortEstimator>(std::move(db_size), workload);
    });
    AddModel("SpannerWithStallTime", [](std::shared_ptr<const DBSize> db_size, const Workload& workload) {
        return std::make_shared<SpannerWithStallTimeLatencyAndAbortEstimator>(std::move(db_size), workload);
    });
}

std::vector<BenchmarkResult> LatencyBenchmark::Run() const {
    std::vector<BenchmarkResult> results;
    for (const auto& b_workload : workloads_) {
        if (!b_workload || !b_workload->db_size || !b_workload->workload) continue;
        for (const auto& model_pair : models_) {
            const auto& model_name = model_pair.first;
            const auto& creator = model_pair.second;
            
            try {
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
            } catch (...) {
                // If a model is not supported for a particular workload configuration, skip
            }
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
                    ConflictProbability cp = ConflictProbEvaluator::Evaluate(
                        *txn_types[i].kTxnType.kTxnDataAccessPattern,
                        *txn_types[j].kTxnType.kTxnDataAccessPattern,
                        *b_workload->db_size
                    );
                    results.push_back({
                        b_workload,
                        i,
                        j,
                        cp
                    });
                } catch (...) {
                    // Skip if evaluation fails or is unsupported
                }
            }
        }
    }
    return results;
}

} // namespace performance

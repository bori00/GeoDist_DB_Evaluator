//
// Created by bori on 6/29/26.
//

#include "BenchmarkCsvWriter.h"
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace performance {

struct LatencyRow {
    double avg;
    double p25;
    double p50;
    double p75;
    double p90;
    double p99;
    double p100;
};

static LatencyRow ExtractRow(const std::shared_ptr<Latency>& latency) {
    if (auto const_lat = std::dynamic_pointer_cast<ConstantLatency>(latency)) {
        double val = const_lat->kLatencyMs;
        return {val, val, val, val, val, val, val};
    } else if (auto dist_lat = std::dynamic_pointer_cast<DistributionOfLatency>(latency)) {
        double median = dist_lat->GetPercentile(0.50);
        return {
            dist_lat->GetAverage(),
            dist_lat->GetPercentile(0.25),
            median,
            dist_lat->GetPercentile(0.75),
            dist_lat->GetPercentile(0.9),
            dist_lat->GetPercentile(0.99),
            dist_lat->GetPercentile(1.0)
        };
    }
    throw std::runtime_error("Unknown Latency subclass type");
}

bool BenchmarkCsvWriter::WriteLatencyResults(const std::string& filepath,
                                             const std::vector<BenchmarkResult>& results,
                                             bool write_success,
                                             bool write_abort,
                                             bool write_overall) {
    std::ofstream file(filepath);
    if (!file.is_open()) {
        return false;
    }

    // Write header
    file << "workload,model,txn_index,txn_name,txn_category,latency_type,avg,p25,p50,p75,p90,p99,p100\n";

    for (const auto& result : results) {
        const auto& workload_ptr = result.workload;
        if (!workload_ptr || !workload_ptr->workload) continue;
        for (size_t i = 0; i < workload_ptr->workload->kTxnTypes.size(); ++i) {
            const auto& txn_type_data = workload_ptr->workload->kTxnTypes[i];
            std::string category_str;
            const auto& geo = txn_type_data.kTxnType.kTxnGeoCategory;
            std::string dist = geo.kDistribution.ToString();
            std::string loc = (geo.kLocality == TransactionLocality(TransactionLocality::Home)) ? "Home" : "Remote";
            std::string rep = (geo.kDataReplication == TransactionDataReplication(TransactionDataReplication::SRR)) ? "SRR" : "MRR";
            category_str = dist + "_" + loc + "_" + rep;

            // Success latency row
            if (write_success && i < result.success_latencies.size() && result.success_latencies[i]) {
                try {
                    LatencyRow row = ExtractRow(result.success_latencies[i]);
                    file << workload_ptr->name << ","
                         << result.model_name << ","
                         << i << ","
                         << txn_type_data.kTxnType.kName << ","
                         << category_str << ","
                         << "Success,"
                         << row.avg << ","
                         << row.p25 << ","
                         << row.p50 << ","
                         << row.p75 << ","
                         << row.p90 << ","
                         << row.p99 << ","
                         << row.p100 << "\n";
                } catch (...) {
                    // Skip if failed to parse
                }
            }

            // Abort latency row
            if (write_abort && i < result.abort_latencies.size() && result.abort_latencies[i]) {
                try {
                    LatencyRow row = ExtractRow(result.abort_latencies[i]);
                    file << workload_ptr->name << ","
                         << result.model_name << ","
                         << i << ","
                         << txn_type_data.kTxnType.kName << ","
                         << category_str << ","
                         << "Abort,"
                         << row.avg << ","
                         << row.p25 << ","
                         << row.p50 << ","
                         << row.p75 << ","
                         << row.p90 << ","
                         << row.p99 << ","
                         << row.p100 << "\n";
                } catch (...) {
                    // Skip if failed to parse
                }
            }

            // Overall latency row
            if (write_overall && i < result.overall_latencies.size() && result.overall_latencies[i]) {
                try {
                    LatencyRow row = ExtractRow(result.overall_latencies[i]);
                    file << workload_ptr->name << ","
                         << result.model_name << ","
                         << i << ","
                         << txn_type_data.kTxnType.kName << ","
                         << category_str << ","
                         << "Overall,"
                         << row.avg << ","
                         << row.p25 << ","
                         << row.p50 << ","
                         << row.p75 << ","
                         << row.p90 << ","
                         << row.p99 << ","
                         << row.p100 << "\n";
                } catch (...) {
                    // Skip if failed to parse
                }
            }
        }
    }

    file.close();
    return true;
}

bool BenchmarkCsvWriter::WriteAbortProbabilityResults(const std::string& filepath, const std::vector<BenchmarkResult>& results) {
    std::ofstream file(filepath);
    if (!file.is_open()) {
        return false;
    }

    // Write header
    file << "workload,model,txn_index,txn_name,txn_category,attempt,abort_probability\n";

    for (const auto& result : results) {
        const auto& workload_ptr = result.workload;
        if (!workload_ptr || !workload_ptr->workload) continue;
        for (size_t i = 0; i < workload_ptr->workload->kTxnTypes.size(); ++i) {
            const auto& txn_type_data = workload_ptr->workload->kTxnTypes[i];
            std::string category_str;
            const auto& geo = txn_type_data.kTxnType.kTxnGeoCategory;
            std::string dist = geo.kDistribution.ToString();
            std::string loc = (geo.kLocality == TransactionLocality(TransactionLocality::Home)) ? "Home" : "Remote";
            std::string rep = (geo.kDataReplication == TransactionDataReplication(TransactionDataReplication::SRR)) ? "SRR" : "MRR";
            category_str = dist + "_" + loc + "_" + rep;

            if (i < result.abort_rates.size() && result.abort_rates[i]) {
                const auto& rate_obj = result.abort_rates[i];
                if (rate_obj->IsConstant()) {
                    file << workload_ptr->name << ","
                         << result.model_name << ","
                         << i << ","
                         << txn_type_data.kTxnType.kName << ","
                         << category_str << ","
                         << 0 << ","
                         << rate_obj->GetConstantRate() << "\n";
                } else {
                    const auto& rates = rate_obj->GetAttemptRates();
                    for (size_t attempt = 0; attempt < rates.size(); ++attempt) {
                        file << workload_ptr->name << ","
                             << result.model_name << ","
                             << i << ","
                             << txn_type_data.kTxnType.kName << ","
                             << category_str << ","
                             << attempt << ","
                             << rates[attempt] << "\n";
                    }
                }
            }
        }
    }

    file.close();
    return true;
}

bool BenchmarkCsvWriter::WriteConflictResults(const std::string& filepath, const std::vector<ConflictBenchmarkResult>& results) {
    std::ofstream file(filepath);
    if (!file.is_open()) {
        return false;
    }

    // Write header
    file << "workload,blocker_index,blocker_name,blocker_category,blocked_index,blocked_name,blocked_category,prob_rw,prob_wr,prob_ww\n";

    for (const auto& result : results) {
        const auto& workload_ptr = result.workload;
        if (!workload_ptr || !workload_ptr->workload) continue;
        
        size_t i = result.blocker_txn_index;
        size_t j = result.blocked_txn_index;
        const auto& txn_types = workload_ptr->workload->kTxnTypes;
        if (i >= txn_types.size() || j >= txn_types.size()) continue;

        std::string blocker_cat_str;
        {
            const auto& geo = txn_types[i].kTxnType.kTxnGeoCategory;
            std::string dist = geo.kDistribution.ToString();
            std::string loc = (geo.kLocality == TransactionLocality(TransactionLocality::Home)) ? "Home" : "Remote";
            std::string rep = (geo.kDataReplication == TransactionDataReplication(TransactionDataReplication::SRR)) ? "SRR" : "MRR";
            blocker_cat_str = dist + "_" + loc + "_" + rep;
        }

        std::string blocked_cat_str;
        {
            const auto& geo = txn_types[j].kTxnType.kTxnGeoCategory;
            std::string dist = geo.kDistribution.ToString();
            std::string loc = (geo.kLocality == TransactionLocality(TransactionLocality::Home)) ? "Home" : "Remote";
            std::string rep = (geo.kDataReplication == TransactionDataReplication(TransactionDataReplication::SRR)) ? "SRR" : "MRR";
            blocked_cat_str = dist + "_" + loc + "_" + rep;
        }

        file << workload_ptr->name << ","
             << i << ","
             << txn_types[i].kTxnType.kName << ","
             << blocker_cat_str << ","
             << j << ","
             << txn_types[j].kTxnType.kName << ","
             << blocked_cat_str << ","
             << result.conflict_prob.prob_rw << ","
             << result.conflict_prob.prob_wr << ","
             << result.conflict_prob.prob_ww << "\n";
    }

    file.close();
    return true;
}

bool BenchmarkCsvWriter::WritePhaseResults(const std::string& filepath,
                                           const std::vector<PhaseBenchmarkResult>& results) {
    std::ofstream file(filepath);
    if (!file.is_open()) {
        return false;
    }

    size_t num_phases = 4;
    for (const auto& res : results) {
        for (const auto& phases : res.phase_latencies) {
            if (phases.size() > num_phases) {
                num_phases = phases.size();
            }
        }
    }

    file << "workload,model,txn_index,txn_name,txn_category";
    for (size_t p = 0; p < num_phases; ++p) {
        file << ",success_latency_phase_" << p;
    }
    file << "\n";

    for (const auto& result : results) {
        const auto& workload_ptr = result.workload;
        if (!workload_ptr || !workload_ptr->workload) continue;
        for (size_t i = 0; i < workload_ptr->workload->kTxnTypes.size(); ++i) {
            const auto& txn_type_data = workload_ptr->workload->kTxnTypes[i];
            const auto& geo = txn_type_data.kTxnType.kTxnGeoCategory;
            std::string dist = geo.kDistribution.ToString();
            std::string loc = (geo.kLocality == TransactionLocality(TransactionLocality::Home)) ? "Home" : "Remote";
            std::string rep = (geo.kDataReplication == TransactionDataReplication(TransactionDataReplication::SRR)) ? "SRR" : "MRR";
            std::string category_str = dist + "_" + loc + "_" + rep;

            file << workload_ptr->name << ","
                 << result.model_name << ","
                 << i << ","
                 << txn_type_data.kTxnType.kName << ","
                 << category_str;

            const auto& phases = (i < result.phase_latencies.size()) ? result.phase_latencies[i] : std::vector<double>{};
            for (size_t p = 0; p < num_phases; ++p) {
                double val = (p < phases.size()) ? phases[p] : 0.0;
                file << "," << val;
            }
            file << "\n";
        }
    }

    file.close();
    return true;
}

} // namespace performance

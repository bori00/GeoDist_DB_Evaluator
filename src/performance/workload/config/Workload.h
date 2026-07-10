#pragma once
#include <vector>
#include <string>
#include "TxnType.h"
#include "DBSize.h"
#include "ConflictProbEvaluator.h"
#include <json/json.h>
#include <stdexcept>
#include <optional>
#include <cmath>
#include <cassert>

namespace performance {

struct TxnTypeAndData {
    const TxnType kTxnType;
    const double kProportion;

    static TxnTypeAndData FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("TxnTypeAndData must be a JSON object");
        }
        if (!val.isMember("proportion") || !val["proportion"].isNumeric()) {
            throw std::invalid_argument("TxnTypeAndData missing numeric 'proportion'");
        }
        double proportion = val["proportion"].asDouble();
        TxnType txn_type = TxnType::FromJson(val);
        return {txn_type, proportion};
    }
};

class Workload {
public:
    Workload(int k_txn_per_second, const std::vector<TxnTypeAndData> &k_txn_types)
        : kTxnPerSecond(k_txn_per_second),
          kTxnTypes(k_txn_types),
          kInjectedConflictMatrix(std::nullopt) {
        double total_proportion = 0.0;
        for (const auto& txn_type_data : kTxnTypes) {
            total_proportion += txn_type_data.kProportion;
            if (!txn_type_data.kTxnType.kTxnDataAccessPattern) {
                throw std::invalid_argument("TxnDataAccessPattern cannot be empty in standard Workload constructor");
            }
        }
        assert(std::abs(total_proportion - 1.0) < 1e-9);
    }

    Workload(int k_txn_per_second, const std::vector<TxnTypeAndData> &k_txn_types,
             std::vector<std::vector<ConflictProbability>> injected_conflict_matrix)
        : kTxnPerSecond(k_txn_per_second),
          kTxnTypes(k_txn_types),
          kInjectedConflictMatrix(std::move(injected_conflict_matrix)) {
        double total_proportion = 0.0;
        for (const auto& txn_type_data : kTxnTypes) {
            total_proportion += txn_type_data.kProportion;
        }
        assert(std::abs(total_proportion - 1.0) < 1e-9);

        size_t n = kTxnTypes.size();
        if (kInjectedConflictMatrix->size() != n) {
            throw std::invalid_argument("Injected conflict matrix rows must match workload transaction types count");
        }
        for (size_t i = 0; i < n; ++i) {
            if ((*kInjectedConflictMatrix)[i].size() != n) {
                throw std::invalid_argument("Injected conflict matrix columns must match workload transaction types count");
            }
        }

        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                assert(std::abs((*kInjectedConflictMatrix)[i][j].prob_rw - (*kInjectedConflictMatrix)[j][i].prob_wr) < 1e-9);
                assert(std::abs((*kInjectedConflictMatrix)[i][j].prob_wr - (*kInjectedConflictMatrix)[j][i].prob_rw) < 1e-9);
                assert(std::abs((*kInjectedConflictMatrix)[i][j].prob_ww - (*kInjectedConflictMatrix)[j][i].prob_ww) < 1e-9);
            }
        }
    }

    virtual ~Workload() = default;

    const int kTxnPerSecond;
    const std::vector<TxnTypeAndData> kTxnTypes;
    const std::optional<std::vector<std::vector<ConflictProbability>>> kInjectedConflictMatrix;

    static Workload FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("Workload must be a JSON object");
        }
        if (!val.isMember("txn_per_second") || !val["txn_per_second"].isInt()) {
            throw std::invalid_argument("Workload missing integer 'txn_per_second'");
        }
        int txn_per_second = val["txn_per_second"].asInt();

        if (!val.isMember("txn_types") || !val["txn_types"].isArray()) {
            throw std::invalid_argument("Workload missing array 'txn_types'");
        }

        std::vector<TxnTypeAndData> txn_types;
        for (const auto& txn_val : val["txn_types"]) {
            txn_types.push_back(TxnTypeAndData::FromJson(txn_val));
        }

        if (val.isMember("injected_conflict_matrix")) {
            if (!val["injected_conflict_matrix"].isArray()) {
                throw std::invalid_argument("Workload 'injected_conflict_matrix' must be an array");
            }
            std::vector<std::vector<ConflictProbability>> injected_matrix;
            for (const auto& row_val : val["injected_conflict_matrix"]) {
                if (!row_val.isArray()) {
                    throw std::invalid_argument("Workload 'injected_conflict_matrix' rows must be arrays");
                }
                std::vector<ConflictProbability> row;
                for (const auto& cell_val : row_val) {
                    if (!cell_val.isObject()) {
                        throw std::invalid_argument("Workload 'injected_conflict_matrix' cells must be objects");
                    }
                    if (!cell_val.isMember("prob_rw") || !cell_val["prob_rw"].isNumeric() ||
                        !cell_val.isMember("prob_wr") || !cell_val["prob_wr"].isNumeric() ||
                        !cell_val.isMember("prob_ww") || !cell_val["prob_ww"].isNumeric()) {
                        throw std::invalid_argument("ConflictProbability cell missing numeric prob_rw, prob_wr, or prob_ww");
                    }
                    row.push_back({
                        cell_val["prob_rw"].asDouble(),
                        cell_val["prob_wr"].asDouble(),
                        cell_val["prob_ww"].asDouble()
                    });
                }
                injected_matrix.push_back(std::move(row));
            }
            return Workload(txn_per_second, txn_types, std::move(injected_matrix));
        }

        return Workload(txn_per_second, txn_types);
    }
};

struct BenchmarkWorkload {
    std::string name;
    std::shared_ptr<const Workload> workload;
    std::shared_ptr<const DBSize> db_size;

    static BenchmarkWorkload FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("BenchmarkWorkload must be a JSON object");
        }
        if (!val.isMember("name") || !val["name"].isString()) {
            throw std::invalid_argument("BenchmarkWorkload missing string 'name'");
        }
        std::string name = val["name"].asString();

        if (!val.isMember("db_size") || !val["db_size"].isObject()) {
            throw std::invalid_argument("BenchmarkWorkload missing object 'db_size'");
        }
        auto db_size = DBSize::FromJson(val["db_size"]);

        auto workload = std::make_shared<const Workload>(Workload::FromJson(val));

        bool has_per_table_pattern = false;
        for (const auto& txn_type_data : workload->kTxnTypes) {
            if (dynamic_cast<const TxnPerTableDataAccessPattern*>(txn_type_data.kTxnType.kTxnDataAccessPattern.get()) != nullptr) {
                has_per_table_pattern = true;
                break;
            }
        }

        if (has_per_table_pattern) {
            if (dynamic_cast<const MultiTableDBSize*>(db_size.get()) == nullptr) {
                throw std::invalid_argument("Workload has a per-table access pattern, but the db_size is not defined per table (MultiTableDBSize)");
            }
        }

        return {name, std::move(workload), std::move(db_size)};
    }
};

}

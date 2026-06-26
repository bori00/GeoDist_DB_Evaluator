//
// Created by bori on 6/26/26.
//

#pragma once
#include <vector>
#include "TxnType.h"

namespace performance {

struct TxnTypeAndData {
    const TxnType kTxnType;
    const double kProportion;
};

class Workload {
public:
    Workload(int k_txn_per_second, const std::vector<TxnTypeAndData> &k_txn_types)
        : kTxnPerSecond(k_txn_per_second),
          kTxnTypes(k_txn_types) {
    }

    const int kTxnPerSecond;
    const std::vector<TxnTypeAndData> kTxnTypes;
};

}

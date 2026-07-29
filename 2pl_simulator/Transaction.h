#pragma once

#include <cstdint>
#include <vector>
#include "Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

struct Transaction {
    TxnId txn_id{0};
    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;

    Transaction() = default;
    Transaction(TxnId id, TxnCategory cat, std::vector<Key> r_keys = {}, std::vector<Key> w_keys = {})
        : txn_id(id), category(std::move(cat)), read_keys(std::move(r_keys)), write_keys(std::move(w_keys)) {}
};

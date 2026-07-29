#pragma once

#include <vector>
#include "Key.h"
#include "TxnCategory.h"

struct Transaction {
    TxnCategory category;
    std::vector<Key> read_keys;
    std::vector<Key> write_keys;
};

//
// Created by bori on 6/25/26.
//

#pragma once

namespace performance {

class AbstractTxnRegionalDataAccessPattern {
};

class FixedUniformTxnRegionalDataAccessPattern : public AbstractTxnRegionalDataAccessPattern {
public:
    FixedUniformTxnRegionalDataAccessPattern(int k_read_key_count, int k_write_key_count, int k_read_write_key_count)
           : kReadKeyCount(k_read_key_count),
             kWriteKeyCount(k_write_key_count),
             kReadWriteKeyCount(k_read_write_key_count) {
    }

    const int kReadKeyCount;
    const int kWriteKeyCount;
    const int kReadWriteKeyCount;
};

}

//
// Created by bori on 6/25/26.
//

#pragma once

namespace performance {

class AbstractTxnRegionalDataAccessPattern {
public:
    virtual ~AbstractTxnRegionalDataAccessPattern() = default;
};

/**
 * Each transaction accesses a fixed number of keys for read-only, for write-only and for read-modify-write.
 * The accessed keys are selected uniformly at random out of all keys available in the region.
 */
class FixedUniformTxnRegionalDataAccessPattern : public AbstractTxnRegionalDataAccessPattern {
public:
    FixedUniformTxnRegionalDataAccessPattern(int k_read_key_count, int k_write_key_count, int k_read_write_key_count)
           : kReadKeyCount(k_read_key_count),
             kWriteKeyCount(k_write_key_count){
    }

    const int kReadKeyCount;
    const int kWriteKeyCount;
};

}

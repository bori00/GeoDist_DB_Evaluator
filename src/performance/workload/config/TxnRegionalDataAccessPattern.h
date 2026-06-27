//
// Created by bori on 6/25/26.
//

#pragma once

namespace performance {

enum class TxnAccessType {
    RO,
    WO,
    RW
};

class AbstractTxnRegionalDataAccessPattern {
public:
    virtual ~AbstractTxnRegionalDataAccessPattern() = default;

    AbstractTxnRegionalDataAccessPattern() : kAccessType(TxnAccessType::RO) {}

    explicit AbstractTxnRegionalDataAccessPattern(TxnAccessType access_type)
        : kAccessType(access_type) {}

    const TxnAccessType kAccessType;
};

/**
 * Each transaction accesses a fixed number of keys for read-only, for write-only and for read-modify-write.
 * The accessed keys are selected uniformly at random out of all keys available in the region.
 */
class FixedUniformTxnRegionalDataAccessPattern : public AbstractTxnRegionalDataAccessPattern {
public:
    FixedUniformTxnRegionalDataAccessPattern(int k_read_key_count, int k_write_key_count)
           : AbstractTxnRegionalDataAccessPattern(
                 (k_read_key_count > 0 && k_write_key_count > 0) ? TxnAccessType::RW :
                 (k_write_key_count > 0) ? TxnAccessType::WO : TxnAccessType::RO
             ),
             kReadKeyCount(k_read_key_count),
             kWriteKeyCount(k_write_key_count){
    }

    const int kReadKeyCount;
    const int kWriteKeyCount;
};

}

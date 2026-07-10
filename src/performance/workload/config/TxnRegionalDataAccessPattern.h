//
// Created by bori on 6/25/26.
//

#pragma once
#include <json/json.h>
#include <stdexcept>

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
    FixedUniformTxnRegionalDataAccessPattern(unsigned int k_read_key_count, unsigned int k_write_key_count)
           : AbstractTxnRegionalDataAccessPattern(
                 (k_read_key_count > 0 && k_write_key_count > 0) ? TxnAccessType::RW :
                 (k_write_key_count > 0) ? TxnAccessType::WO : TxnAccessType::RO
             ),
             kReadKeyCount(k_read_key_count),
             kWriteKeyCount(k_write_key_count){
    }

    const unsigned int kReadKeyCount;
    const unsigned int kWriteKeyCount;

    static FixedUniformTxnRegionalDataAccessPattern FromJson(const Json::Value& val) {
        if (!val.isObject()) {
            throw std::invalid_argument("FixedUniformTxnRegionalDataAccessPattern must be a JSON object");
        }
        if (!val.isMember("read_key_count") || !val["read_key_count"].isUInt() ||
            !val.isMember("write_key_count") || !val["write_key_count"].isUInt()) {
            throw std::invalid_argument("FixedUniformTxnRegionalDataAccessPattern missing 'read_key_count' or 'write_key_count' as unsigned integers");
        }
        return FixedUniformTxnRegionalDataAccessPattern(
            val["read_key_count"].asUInt(),
            val["write_key_count"].asUInt()
        );
    }
};

}

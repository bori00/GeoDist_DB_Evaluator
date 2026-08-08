#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>

class TxnTableDataAccessPattern {
public:
    std::string kTableName;

    explicit TxnTableDataAccessPattern(std::string table_name)
        : kTableName(std::move(table_name)) {}

    virtual ~TxnTableDataAccessPattern() = default;
};

class GlobalTxnTableDataAccessPattern : public TxnTableDataAccessPattern {
public:
    uint32_t kNumKeysToRead;
    uint32_t kNumKeysToWrite;

    GlobalTxnTableDataAccessPattern(std::string table_name, uint32_t num_keys_to_read = 0, uint32_t num_keys_to_write = 0)
        : TxnTableDataAccessPattern(std::move(table_name)),
          kNumKeysToRead(num_keys_to_read),
          kNumKeysToWrite(num_keys_to_write) {}
};

struct RegionAccessPattern {
    uint32_t kNumKeysToRead;
    uint32_t kNumKeysToWrite;

    RegionAccessPattern(uint32_t num_keys_to_read = 0, uint32_t num_keys_to_write = 0)
        : kNumKeysToRead(num_keys_to_read), kNumKeysToWrite(num_keys_to_write) {}
};

class RegionalTxnTableDataAccessPattern : public TxnTableDataAccessPattern {
public:
    std::map<uint32_t, RegionAccessPattern> kRegionAccessPatterns;

    RegionalTxnTableDataAccessPattern(std::string table_name, std::map<uint32_t, RegionAccessPattern> region_patterns = {})
        : TxnTableDataAccessPattern(std::move(table_name)),
          kRegionAccessPatterns(std::move(region_patterns)) {}
};

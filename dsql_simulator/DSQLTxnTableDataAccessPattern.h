#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>

class DSQLTxnTableDataAccessPattern {
public:
    std::string kTableName;

    explicit DSQLTxnTableDataAccessPattern(std::string table_name)
        : kTableName(std::move(table_name)) {}

    virtual ~DSQLTxnTableDataAccessPattern() = default;
};

class DSQLGlobalTxnTableDataAccessPattern : public DSQLTxnTableDataAccessPattern {
public:
    uint32_t kNumKeysToRead;
    uint32_t kNumKeysToWrite;

    DSQLGlobalTxnTableDataAccessPattern(std::string table_name, uint32_t num_keys_to_read = 0, uint32_t num_keys_to_write = 0)
        : DSQLTxnTableDataAccessPattern(std::move(table_name)),
          kNumKeysToRead(num_keys_to_read),
          kNumKeysToWrite(num_keys_to_write) {}
};

struct DSQLRegionAccessPattern {
    uint32_t kNumKeysToRead;
    uint32_t kNumKeysToWrite;

    DSQLRegionAccessPattern(uint32_t num_keys_to_read = 0, uint32_t num_keys_to_write = 0)
        : kNumKeysToRead(num_keys_to_read), kNumKeysToWrite(num_keys_to_write) {}
};

class DSQLRegionalTxnTableDataAccessPattern : public DSQLTxnTableDataAccessPattern {
public:
    std::map<uint32_t, DSQLRegionAccessPattern> kRegionAccessPatterns;

    DSQLRegionalTxnTableDataAccessPattern(std::string table_name, std::map<uint32_t, DSQLRegionAccessPattern> region_patterns = {})
        : DSQLTxnTableDataAccessPattern(std::move(table_name)),
          kRegionAccessPatterns(std::move(region_patterns)) {}
};

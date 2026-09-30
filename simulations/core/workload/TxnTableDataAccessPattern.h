#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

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

/// Total keys read (@p reads) or written across @p patterns.
inline uint64_t CountKeys(const std::vector<std::shared_ptr<TxnTableDataAccessPattern>>& patterns, bool reads) {
    uint64_t n = 0;
    for (const auto& pat : patterns) {
        if (auto global = std::dynamic_pointer_cast<GlobalTxnTableDataAccessPattern>(pat)) {
            n += reads ? global->kNumKeysToRead : global->kNumKeysToWrite;
        } else if (auto regional = std::dynamic_pointer_cast<RegionalTxnTableDataAccessPattern>(pat)) {
            for (const auto& [r_id, access] : regional->kRegionAccessPatterns) {
                n += reads ? access.kNumKeysToRead : access.kNumKeysToWrite;
            }
        }
    }
    return n;
}

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>
#include "Key.h"
#include "TxnCategory.h"

using TxnId = uint64_t;

enum class SSITxnStatus {
    ACTIVE,
    PREPARED,
    ABORTED,
    COMMITTED
};

using TxnStatus = SSITxnStatus;

struct SSITransaction {
    TxnId txn_id{0};
    size_t category_index{0};
    const double start_timestamp{0.0};
    double original_start_time_ms{0.0};
    mutable std::optional<double> end_timestamp;
    mutable bool is_aborted{false};
    SSITxnStatus status{SSITxnStatus::ACTIVE};

    SSITxnCategory category;
    std::vector<SSIKey> read_keys;
    std::vector<SSIKey> write_keys;

    int read_keys_to_acquire_count_{0};
    int write_keys_to_acquire_count_{0};
    int attempt_count{1};

    std::unordered_set<std::shared_ptr<SSITransaction>> in_RW_conflicts;

    SSITransaction() = default;
    SSITransaction(TxnId id,
                   SSITxnCategory cat,
                   std::vector<SSIKey> r_keys = {},
                   std::vector<SSIKey> w_keys = {},
                   double start_time = 0.0,
                   size_t cat_idx = 0,
                   double orig_start_time = -1.0)
        : txn_id(id),
          category_index(cat_idx),
          start_timestamp(start_time),
          original_start_time_ms(orig_start_time >= 0.0 ? orig_start_time : start_time),
          status(SSITxnStatus::ACTIVE),
          category(std::move(cat)),
          read_keys(std::move(r_keys)),
          write_keys(std::move(w_keys)),
          read_keys_to_acquire_count_(static_cast<int>(read_keys.size())),
          write_keys_to_acquire_count_(static_cast<int>(write_keys.size())),
          attempt_count(1) {}
};

using Transaction = SSITransaction;

/**
 * @brief Strict total order over transaction attempts.
 *
 * The conflict and lock sets are keyed by shared_ptr, i.e. by heap address,
 * which differs between processes. That is fine for membership, but any list
 * whose order reaches the simulation outcome must be ordered explicitly.
 *
 * txn_id alone is NOT unique: a retry reuses its predecessor's txn_id (see
 * TxnRetryArrival), so attempt_count breaks the tie. Together they identify an
 * attempt uniquely.
 */
struct SSIAttemptLess {
    bool operator()(const std::shared_ptr<SSITransaction>& a,
                    const std::shared_ptr<SSITransaction>& b) const {
        if (!a || !b) return static_cast<bool>(b) && !a;
        if (a->txn_id != b->txn_id) return a->txn_id < b->txn_id;
        return a->attempt_count < b->attempt_count;
    }
};

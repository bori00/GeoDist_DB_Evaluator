#pragma once

#include <memory>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <random>
#include "Transaction.h"

using TxnPtr = std::shared_ptr<Transaction>;

class DeadlockDetector {
private:
    std::unordered_map<TxnPtr, std::unordered_set<TxnPtr>> adj_out_;
    std::unordered_map<TxnPtr, std::unordered_set<TxnPtr>> adj_in_;
    mutable std::mt19937 rng_;

    // Helper BFS function checking if target is reachable from start, populating out_parent map
    bool IsReachable(const TxnPtr& start,
                     const TxnPtr& target,
                     std::unordered_map<TxnPtr, TxnPtr>& out_parent) const;

public:
    DeadlockDetector();
    explicit DeadlockDetector(uint32_t seed);

    // Adds a directed edge src -> dst (src is waiting for dst).
    // If adding this edge leads to a deadlock, returns a list of transactions to be aborted.
    // Otherwise, returns an empty vector.
    std::vector<TxnPtr> AddEdge(const TxnPtr& src, const TxnPtr& dst);

    // Removes a node from the system (graph), removing all edges in and out from that node.
    void RemoveNode(const TxnPtr& node);

    // Clears all stored edges and nodes.
    void Clear();

    // Helper methods for inspecting graph state
    bool HasNode(const TxnPtr& node) const;
    bool HasEdge(const TxnPtr& src, const TxnPtr& dst) const;
    size_t NodeCount() const;
    size_t EdgeCount() const;
};

#include "DeadlockDetector.h"
#include <queue>
#include <algorithm>
#include <stdexcept>

DeadlockDetector::DeadlockDetector() : rng_(1337) {}

DeadlockDetector::DeadlockDetector(uint32_t seed) : rng_(seed) {}

bool DeadlockDetector::IsReachable(const TxnPtr& start,
                                   const TxnPtr& target,
                                   std::unordered_map<TxnPtr, TxnPtr>& out_parent) const {
    if (!start || !target) {
        return false;
    }

    out_parent.clear();
    std::queue<TxnPtr> q;
    std::unordered_set<TxnPtr> visited;

    q.push(start);
    visited.insert(start);

    while (!q.empty()) {
        TxnPtr curr = q.front();
        q.pop();

        if (curr == target) {
            return true;
        }

        auto it = adj_out_.find(curr);
        if (it != adj_out_.end()) {
            for (const auto& next_node : it->second) {
                if (visited.find(next_node) == visited.end()) {
                    visited.insert(next_node);
                    out_parent[next_node] = curr;
                    q.push(next_node);
                }
            }
        }
    }

    return false;
}

std::vector<TxnPtr> DeadlockDetector::AddEdge(const TxnPtr& src, const TxnPtr& dst) {
    if (!src || !dst) {
        return {};
    }

    // Check if self-loop deadlock
    if (src == dst) {
        throw std::invalid_argument("Self loops are not allowed in DeadlockDetector (src == dst).");
    }

    // Check if edge already exists
    if (adj_out_[src].find(dst) != adj_out_[src].end()) {
        // Edge already present, no new cycle created by duplicate addition
        return {};
    }

    // Insert edge src -> dst
    adj_out_[src].insert(dst);
    adj_in_[dst].insert(src);

    // Perform BFS from dst to see if src is reachable (which indicates a cycle)
    std::unordered_map<TxnPtr, TxnPtr> parent;
    if (IsReachable(dst, src, parent)) {
        // Reconstruct cycle nodes
        std::vector<TxnPtr> cycle;
        TxnPtr curr = src;
        cycle.push_back(curr);

        while (curr != dst) {
            auto pit = parent.find(curr);
            if (pit != parent.end()) {
                curr = pit->second;
                cycle.push_back(curr);
            } else {
                break;
            }
        }

        // Select a victim transaction to abort randomly from the cycle
        std::uniform_int_distribution<size_t> dist(0, cycle.size() - 1);
        TxnPtr victim = cycle[dist(rng_)];

        // Remove victim node and its edges from graph
        RemoveNode(victim);

        return {victim};
    }

    return {};
}

void DeadlockDetector::RemoveNode(const TxnPtr& node) {
    if (!node) {
        return;
    }

    // Remove outgoing edges node -> dst
    auto out_it = adj_out_.find(node);
    if (out_it != adj_out_.end()) {
        for (const auto& dst : out_it->second) {
            auto in_it = adj_in_.find(dst);
            if (in_it != adj_in_.end()) {
                in_it->second.erase(node);
                if (in_it->second.empty()) {
                    adj_in_.erase(in_it);
                }
            }
        }
        adj_out_.erase(out_it);
    }

    // Remove incoming edges src -> node
    auto in_it = adj_in_.find(node);
    if (in_it != adj_in_.end()) {
        for (const auto& src : in_it->second) {
            auto out_it2 = adj_out_.find(src);
            if (out_it2 != adj_out_.end()) {
                out_it2->second.erase(node);
                if (out_it2->second.empty()) {
                    adj_out_.erase(out_it2);
                }
            }
        }
        adj_in_.erase(in_it);
    }
}

void DeadlockDetector::Clear() {
    adj_out_.clear();
    adj_in_.clear();
}

bool DeadlockDetector::HasNode(const TxnPtr& node) const {
    if (!node) return false;
    return adj_out_.find(node) != adj_out_.end() || adj_in_.find(node) != adj_in_.end();
}

bool DeadlockDetector::HasEdge(const TxnPtr& src, const TxnPtr& dst) const {
    if (!src || !dst) return false;
    auto it = adj_out_.find(src);
    if (it == adj_out_.end()) return false;
    return it->second.find(dst) != it->second.end();
}

size_t DeadlockDetector::NodeCount() const {
    std::unordered_set<TxnPtr> nodes;
    for (const auto& kv : adj_out_) {
        nodes.insert(kv.first);
        for (const auto& dst : kv.second) {
            nodes.insert(dst);
        }
    }
    for (const auto& kv : adj_in_) {
        nodes.insert(kv.first);
    }
    return nodes.size();
}

size_t DeadlockDetector::EdgeCount() const {
    size_t count = 0;
    for (const auto& kv : adj_out_) {
        count += kv.second.size();
    }
    return count;
}

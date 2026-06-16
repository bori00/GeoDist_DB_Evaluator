//
// Created by bori on 6/15/26.
//

#include <assert.h>
#include <string>
#include <vector>

#pragma once

// TODO(bori00): 1. separate the failure model strategies as well. Maybe don't call it strategy, cause it's a passive object
// TODO(bori00): 2. create a factory for getting the right availability evaluator

namespace data_placement {
    class DataPlacementStrategy {
    public:
        virtual ~DataPlacementStrategy() = default;
        virtual std::string GetType() const = 0; // Or use a dynamic_cast/enum approach
    };

    /*
     * Assumptions:
     * * each shard is stored on <replicas_per_shard_count> nodes, which are randomly selected.
     * Each of these nodes stores exactly one replica of the shard
     */
    // TODO(bori00): maybe separate into different classes if shards_share_devices or not.
    class RandomPlacementStrategy : public DataPlacementStrategy {
    public:
        RandomPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, bool shards_share_devices)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kMaxLosableNodesPerShardCount(max_losable_nodes_per_shard_count),
        kReplicasPerShardCount(replicas_per_shard_count), kShardsShareDevices(shards_share_devices) {}

        std::string GetType() const override { return "Random"; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kMaxLosableNodesPerShardCount;
        const int kReplicasPerShardCount;
        const bool kShardsShareDevices;
    };

    class HomeRegionPlacementStrategy : public DataPlacementStrategy {
    public:
        HomeRegionPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, int replicas_in_home_region_count, const std::vector<int>& shards_per_home_region_dist)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kMaxLosableNodesPerShardCount(max_losable_nodes_per_shard_count),
        kReplicasPerShardCount(replicas_per_shard_count),
        kShardsPerHomeRegionDist(shards_per_home_region_dist), kReplicasInHomeRegionCount(replicas_in_home_region_count) {
            assert(kRegionCount == kShardsPerHomeRegionDist.size());
        }

        std::string GetType() const override { return "HomeRegion"; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kMaxLosableNodesPerShardCount;
        const int kReplicasPerShardCount;
        const int kReplicasInHomeRegionCount;
        const std::vector<int>& kShardsPerHomeRegionDist;
    };

    class MultipleHomeRegionsPlacementStrategy : public DataPlacementStrategy {
    public:
        MultipleHomeRegionsPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, int home_regions_count)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kMaxLosableNodesPerShardCount(max_losable_nodes_per_shard_count),
        kReplicasPerShardCount(replicas_per_shard_count), kHomeRegionsCount(home_regions_count) {}

        std::string GetType() const override { return "MultipleHomeRegions"; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kMaxLosableNodesPerShardCount;
        const int kReplicasPerShardCount;
        const int kHomeRegionsCount;
    };
}

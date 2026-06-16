//
// Created by bori on 6/15/26.
//

#include <assert.h>
#include <string>
#include <vector>

#pragma once

// TODO(bori00): 1. separate the failure model strategies as well. Maybe don't call it strategy, cause it's a passive object
// TODO(bori00): 2. create a factory for getting the right mttr_success_prob evaluator

namespace data_placement {
    class PlacementStrategy {
    public:
        virtual ~PlacementStrategy() = default;
        virtual std::string GetType() const = 0; // Or use a dynamic_cast/enum approach
    };

    /*
     * Assumptions:
     * * each shard is stored on <replicas_per_shard_count> nodes, which are randomly selected.
     * Each of these nodes stores exactly one replica of the shard
     */
    // TODO(bori00): maybe separate into different classes if shards_share_devices or not.
    class RandomPlacementStrategy : public PlacementStrategy {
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

    class RegionPlacementStrategy : public PlacementStrategy {
    public:
        RegionPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, int replicas_in_home_region_count, const std::vector<int>& shards_per_home_region_dist)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kMaxLosableNodesPerShardCount(max_losable_nodes_per_shard_count),
        kReplicasPerShardCount(replicas_per_shard_count),
        kShardsPerRegionDist(shards_per_home_region_dist), kReplicasInRegionCount(replicas_in_home_region_count) {
            assert(kRegionCount == kShardsPerRegionDist.size());
        }

        std::string GetType() const override { return "Region"; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kMaxLosableNodesPerShardCount;
        const int kReplicasPerShardCount;
        const int kReplicasInRegionCount;
        const std::vector<int>& kShardsPerRegionDist;
    };

    class MultiRegionsPlacementStrategy : public PlacementStrategy {
    public:
        MultiRegionsPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int max_losable_nodes_per_shard_count, int replicas_per_shard_count, int home_regions_count)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kMaxLosableNodesPerShardCount(max_losable_nodes_per_shard_count),
        kReplicasPerShardCount(replicas_per_shard_count), kRegionsCount(home_regions_count) {}

        std::string GetType() const override { return "MultiRegions"; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kMaxLosableNodesPerShardCount;
        const int kReplicasPerShardCount;
        const int kRegionsCount;
    };
}

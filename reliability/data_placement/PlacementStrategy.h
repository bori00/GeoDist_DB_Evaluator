//
// Created by bori on 6/15/26.
//

#include <assert.h>
#include <string>
#include <vector>
#include <memory>

#pragma once

namespace data_placement {

    enum class PlacementType {
        Random,
        SingleRegion,
        MultiRegions
    };

    class PlacementStrategy {
    public:
        virtual ~PlacementStrategy() = default;
        virtual PlacementType GetType() const = 0;
        virtual int GetReplicasPerShardCount() const = 0;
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
        int replicas_per_shard_count, bool shards_share_devices)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kReplicasPerShardCount(replicas_per_shard_count), kShardsShareDevices(shards_share_devices) {}

        PlacementType GetType() const override { return PlacementType::Random; }
        int GetReplicasPerShardCount() const override { return kReplicasPerShardCount; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kReplicasPerShardCount;
        const bool kShardsShareDevices;
    };

    class RegionPlacementStrategy : public PlacementStrategy {
    public:
        RegionPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int replicas_per_shard_count, int replicas_in_region_count, const std::vector<int>& shards_per_region_dist)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kReplicasPerShardCount(replicas_per_shard_count),
        kShardsPerRegionDist(shards_per_region_dist), kReplicasInRegionCount(replicas_in_region_count) {
            assert(kRegionCount == kShardsPerRegionDist.size());
        }

        PlacementType GetType() const override { return PlacementType::SingleRegion; }
        int GetReplicasPerShardCount() const override { return kReplicasPerShardCount; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kReplicasPerShardCount;
        const int kReplicasInRegionCount;
        const std::vector<int>& kShardsPerRegionDist;
    };

    class MultiRegionsPlacementStrategy : public PlacementStrategy {
    public:
        MultiRegionsPlacementStrategy(int region_count, int AZ_per_region_count, int node_count, int shard_count,
        int replicas_per_shard_count, int home_regions_count)
            : kRegionCount(region_count), kAZPerRegionCount(AZ_per_region_count), kNodeCount(node_count), kShardCount(shard_count),
        kReplicasPerShardCount(replicas_per_shard_count), kRegionsCount(home_regions_count) {}

        PlacementType GetType() const override { return PlacementType::MultiRegions; }
        int GetReplicasPerShardCount() const override { return kReplicasPerShardCount; }

        const int kRegionCount;
        const int kAZPerRegionCount;
        const int kNodeCount;
        const int kShardCount;
        const int kReplicasPerShardCount;
        const int kRegionsCount;
    };
}

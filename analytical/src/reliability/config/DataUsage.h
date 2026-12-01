//
// Created by bori on 6/16/26.
//

#pragma once

namespace reliability {

enum class ReplicationModel {
    Sync,
    Quorum
};

struct DataUsage {
    ReplicationModel model;
    int R = 0;
    int W = 0;

    static DataUsage Sync() { return {ReplicationModel::Sync, 0, 0}; }
    static DataUsage Quorum(int r, int w) { return {ReplicationModel::Quorum, r, w}; }
};

}

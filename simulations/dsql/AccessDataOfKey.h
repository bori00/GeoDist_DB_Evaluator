#pragma once

class AccessDataOfKey {
public:
    double last_commit_timestamp_{0.0};

    explicit AccessDataOfKey(double last_commit_ts = 0.0)
        : last_commit_timestamp_(last_commit_ts) {}
};

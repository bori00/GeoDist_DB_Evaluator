#pragma once

class TxnCategory {
public:
    const double read_only_locks_latency_ms;
    const double read_write_locks_latency_ms;

    TxnCategory(double read_only_latency = 0.0, double read_write_latency = 0.0)
        : read_only_locks_latency_ms(read_only_latency),
          read_write_locks_latency_ms(read_write_latency) {}
};

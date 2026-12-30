#pragma once
#include <vector>

namespace live {

struct CoreSample {
    unsigned number = 0;
    unsigned maxMHz = 0;
    unsigned curMHz = 0;
    double   usage  = 0.0;  // real per-core load, 0..100
};

struct Snapshot {
    double cpuUsage = 0.0;  // global, 0..100
    std::vector<CoreSample> cores;
    bool perCoreUsage = false; // per-core load deltas available
    bool perCoreMhz   = false; // APERF/MPERF data available (driver loaded)
};

// Starts the background sampler thread (0.5 s period, idempotent).
// baseMHz: nominal frequency for APERF/MPERF conversion; 0 = autodetect
// from the registry.
void Start(unsigned baseMHz = 0);

// Latest snapshot (thread-safe copy). Empty cores list until Start().
Snapshot Get();

} // namespace live

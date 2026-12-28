#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tm_sensors {

struct MetricResult {
    std::string metric;
    bool valid = false;
    double value = 0.0;
    std::string unit;
    std::string provider;
    std::string status; // ok | unavailable | error | unknown_query
    std::string reason;
    int64_t timestamp_ms = 0;
};

// Demand-driven sensor collection over safe APIs only (PDH, Win32, read-only
// registry). Queries are opened for the metrics requested by a single Collect
// call and groups that are no longer requested are closed immediately; all
// remaining queries are released in the destructor.
class SensorCollector {
public:
    SensorCollector();
    ~SensorCollector();
    SensorCollector(const SensorCollector&) = delete;
    SensorCollector& operator=(const SensorCollector&) = delete;

    std::vector<MetricResult> Collect(const std::vector<std::string>& metrics);
    // Explicit opt-in, default false. Opens only already-published local
    // HWiNFO shared memory when temperature/power metrics are requested.
    void SetHwinfoSharedMemoryEnabled(bool enabled);
    void ReleaseAll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

int64_t NowEpochMs();

} // namespace tm_sensors

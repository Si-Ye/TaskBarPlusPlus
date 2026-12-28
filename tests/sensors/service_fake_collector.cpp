// Links the real helper service with deterministic synthetic providers. There
// are no GPU/device/PDH accesses in the timeout and lifecycle integration tests.
#include "SensorCollector.h"
#include <windows.h>

namespace tm_sensors {
struct SensorCollector::Impl { bool hwinfo = false; };
SensorCollector::SensorCollector() : impl_(std::make_unique<Impl>()) {}
SensorCollector::~SensorCollector() = default;
void SensorCollector::ReleaseAll() {}
void SensorCollector::SetHwinfoSharedMemoryEnabled(bool enabled) { impl_->hwinfo = enabled; }
int64_t NowEpochMs() {
    FILETIME time{}; GetSystemTimeAsFileTime(&time);
    ULARGE_INTEGER value{}; value.LowPart = time.dwLowDateTime; value.HighPart = time.dwHighDateTime;
    return static_cast<int64_t>((value.QuadPart - 116444736000000000ULL) / 10000);
}
std::vector<MetricResult> SensorCollector::Collect(const std::vector<std::string>& metrics) {
    std::vector<MetricResult> results;
    for (const auto& metric : metrics) {
        if (metric == "cpu.load_percent") Sleep(250);
        MetricResult result;
        result.metric = metric;
        result.valid = metric != "cpu.temperature_c" || impl_->hwinfo;
        result.value = 42;
        result.unit = metric == "cpu.temperature_c" ? "degC" : "MiB";
        result.provider = "synthetic";
        result.status = result.valid ? "ok" : "unavailable";
        result.timestamp_ms = NowEpochMs();
        results.push_back(std::move(result));
    }
    return results;
}
}

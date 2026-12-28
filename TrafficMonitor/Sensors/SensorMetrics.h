#pragma once
// Catalog of metrics exposed by TrafficMonitorSensors.exe. The helper keeps the
// safe path (PDH / Win32 / read-only registry); metrics that need vendor or
// kernel drivers are listed explicitly as unavailable so callers get a
// deterministic answer instead of silently missing data.

#include <string>
#include <vector>

namespace tm_sensors {

struct MetricInfo {
    const char* name;
    const char* unit;
    const char* provider;
    const char* description;
};

inline const std::vector<MetricInfo>& GetMetricCatalog() {
    static const std::vector<MetricInfo> catalog = {
        {"cpu.load_percent", "%", "pdh",
         "Total CPU utilization from PDH Processor Information(_Total) % Processor Utility (falls back to % Processor Time)."},
        {"cpu.frequency_mhz", "MHz", "pdh+powrprof",
         "Effective CPU frequency from PDH % Processor Performance scaled by CallNtPowerInformation(ProcessorInformation).MaxMhz."},
        {"cpu.temperature_c", "degC", "hwinfo-shared-memory (opt-in)",
         "Hottest published CPU package, only from explicitly enabled passive HWiNFO shared memory; unavailable by default."},
        {"cpu.power_w", "W", "hwinfo-shared-memory (opt-in)",
         "Sum of published CPU package power from an already-running HWiNFO instance; unavailable by default."},
        {"gpu.load_percent", "%", "pdh",
         "Busiest physical engine across all GPUs; process samples are summed only for the same adapter LUID/physical GPU/engine."},
        {"gpu.active_load_percent", "%", "pdh-active",
         "Load of the sole directly connected PCI display adapter on AC power. No value when the route cannot be confirmed."},
        {"gpu.vram_used_mb", "MiB", "pdh",
         "Whole-machine dedicated GPU memory in use, summed once per physical PDH adapter (1024*1024 bytes per MiB)."},
        {"gpu.vram_total_mb", "MiB", "registry+pnp",
         "Whole-machine dedicated capacity summed across present physical PnP display devices' read-only driver registry keys; incomplete data is unavailable."},
        {"gpu.temperature_c", "degC", "hwinfo-shared-memory (opt-in)",
         "Hottest published GPU temperature from explicitly enabled passive HWiNFO shared memory; no vendor API access."},
        {"gpu.power_w", "W", "hwinfo-shared-memory (opt-in)",
         "Sum of published GPU board power from explicitly enabled passive HWiNFO shared memory; partial chip-power labels excluded."},
        {"memory.used_percent", "%", "win32",
         "Physical memory load from GlobalMemoryStatusEx.dwMemoryLoad."},
        {"memory.used_mb", "MiB", "win32",
         "Physical memory in use from GlobalMemoryStatusEx (total minus available)."},
        {"memory.total_mb", "MiB", "win32",
         "Installed physical memory from GlobalMemoryStatusEx.ullTotalPhys."},
        {"memory.committed_mb", "MiB", "win32",
         "System committed memory from GetPerformanceInfo (CommitTotal * PageSize)."},
        {"disk.usage_percent", "%", "pdh",
         "Total physical disk busy percentage (100 - PDH PhysicalDisk(_Total)\\% Idle Time, clamped)."},
        {"disk.read_bytes_per_sec", "B/s", "pdh",
         "Total physical disk read throughput from PDH PhysicalDisk(_Total)\\Disk Read Bytes/sec."},
        {"disk.write_bytes_per_sec", "B/s", "pdh",
         "Total physical disk write throughput from PDH PhysicalDisk(_Total)\\Disk Write Bytes/sec."},
        {"disk.temperature_c", "degC", "hwinfo-shared-memory (opt-in)",
         "Hottest published drive temperature, read only from an existing shared memory snapshot."},
        {"thermal.acpi_zone_max_c", "degC", "pdh",
         "Hottest ACPI thermal zone from PDH Thermal Zone Information(*)\\Temperature (Kelvin converted to Celsius). This is a board/ACPI zone, not a CPU package sensor."},
    };
    return catalog;
}

inline const MetricInfo* FindMetricInfo(const std::string& name) {
    for (const auto& item : GetMetricCatalog()) {
        if (name == item.name) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace tm_sensors

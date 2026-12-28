#include "SensorCollector.h"
#include "SensorMetrics.h"
#include "HwinfoSharedMemory.h"
#include "../PdhHardwareQuery/GpuAggregation.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../PdhHardwareQuery/GpuUsage.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <powerbase.h>
#include <psapi.h>
#include <setupapi.h>
#include <devguid.h>
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "uuid.lib")

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

// PROCESSOR_POWER_INFORMATION is not declared by the public Windows SDK
// headers used by this project; mirror the layout that CpuFreq.cpp already
// uses for CallNtPowerInformation(ProcessorInformation).
typedef struct _PROCESSOR_POWER_INFORMATION {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} PROCESSOR_POWER_INFORMATION, *PPROCESSOR_POWER_INFORMATION;

namespace tm_sensors {

int64_t NowEpochMs() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    // 100ns intervals since 1601-01-01; convert to Unix epoch milliseconds.
    const uint64_t unix_100ns = ui.QuadPart - 116444736000000000ULL;
    return static_cast<int64_t>(unix_100ns / 10000ULL);
}

namespace {

constexpr wchar_t kCpuLoadUtility[] = L"\\Processor Information(_Total)\\% Processor Utility";
constexpr wchar_t kCpuLoadTime[] = L"\\Processor Information(_Total)\\% Processor Time";
constexpr wchar_t kCpuFreqPath[] = L"\\Processor Information(_Total)\\% Processor Performance";
constexpr wchar_t kGpuMemoryPath[] = L"\\GPU Adapter Memory(*)\\Dedicated Usage";
constexpr wchar_t kDiskIdlePath[] = L"\\PhysicalDisk(_Total)\\% Idle Time";
constexpr wchar_t kDiskReadPath[] = L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec";
constexpr wchar_t kDiskWritePath[] = L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec";
constexpr wchar_t kThermalPath[] = L"\\Thermal Zone Information(*)\\Temperature";

constexpr unsigned kWarmupMs = 220;

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) {
        return std::string();
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return std::string();
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), needed,
                        nullptr, nullptr);
    return out;
}

std::wstring PdhStatusText(PDH_STATUS status) {
    wchar_t buf[32];
    std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"0x%08lX", static_cast<unsigned long>(status));
    return std::wstring(buf);
}

bool IsValidCounterStatus(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

class LazyPdhQuery {
public:
    ~LazyPdhQuery() { Close(); }
    LazyPdhQuery() = default;
    LazyPdhQuery(const LazyPdhQuery&) = delete;
    LazyPdhQuery& operator=(const LazyPdhQuery&) = delete;

    bool IsOpen() const { return query_ != nullptr; }
    const std::wstring& Error() const { return error_; }

    bool Open(const std::vector<std::wstring>& paths) {
        Close();
        error_.clear();
        PDH_STATUS status = PdhOpenQueryW(nullptr, 0, &query_);
        if (status != ERROR_SUCCESS) {
            error_ = L"PdhOpenQuery failed " + PdhStatusText(status);
            query_ = nullptr;
            return false;
        }
        counters_.assign(paths.size(), nullptr);
        for (size_t i = 0; i < paths.size(); ++i) {
            status = PdhAddCounterW(query_, paths[i].c_str(), 0, &counters_[i]);
            if (status != ERROR_SUCCESS) {
                status = PdhAddEnglishCounterW(query_, paths[i].c_str(), 0, &counters_[i]);
            }
            if (status != ERROR_SUCCESS) {
                error_ = L"PdhAddCounter failed " + PdhStatusText(status) + L" for " + paths[i];
                Close();
                return false;
            }
        }
        return true;
    }

    bool Collect() {
        if (!query_) {
            error_ = L"query is not open";
            return false;
        }
        const PDH_STATUS status = PdhCollectQueryData(query_);
        if (status != ERROR_SUCCESS) {
            error_ = L"PdhCollectQueryData failed " + PdhStatusText(status);
            return false;
        }
        return true;
    }

    bool ReadDouble(size_t index, double& value) {
        if (!query_ || index >= counters_.size() || !counters_[index]) {
            error_ = L"counter is not open";
            return false;
        }
        PDH_FMT_COUNTERVALUE cv{};
        const PDH_STATUS status =
            PdhGetFormattedCounterValue(counters_[index], PDH_FMT_DOUBLE, nullptr, &cv);
        if (status != ERROR_SUCCESS) {
            error_ = L"PdhGetFormattedCounterValue failed " + PdhStatusText(status);
            return false;
        }
        if (!IsValidCounterStatus(cv.CStatus)) {
            error_ = L"counter status " + PdhStatusText(cv.CStatus);
            return false;
        }
        if (!std::isfinite(cv.doubleValue)) {
            error_ = L"counter returned a non-finite value";
            return false;
        }
        value = cv.doubleValue;
        error_.clear();
        return true;
    }

    struct ArrayItem {
        std::wstring instance;
        double value = 0.0;
    };

    bool ReadArray(size_t index, std::vector<ArrayItem>& out) {
        out.clear();
        if (!query_ || index >= counters_.size() || !counters_[index]) {
            error_ = L"counter is not open";
            return false;
        }
        DWORD buffer_size = 0;
        DWORD item_count = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(counters_[index], PDH_FMT_DOUBLE,
                                                         &buffer_size, &item_count, nullptr);
        if (status == ERROR_SUCCESS) {
            error_ = L"no instances";
            return false;
        }
        if (status != PDH_MORE_DATA) {
            error_ = L"PdhGetFormattedCounterArray failed " + PdhStatusText(status);
            return false;
        }
        std::vector<unsigned char> buffer(buffer_size ? buffer_size : 1);
        status = PdhGetFormattedCounterArrayW(
            counters_[index], PDH_FMT_DOUBLE, &buffer_size, &item_count,
            reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
        if (status != ERROR_SUCCESS) {
            error_ = L"PdhGetFormattedCounterArray(2) failed " + PdhStatusText(status);
            return false;
        }
        const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        out.reserve(item_count);
        for (DWORD i = 0; i < item_count; ++i) {
            if (!IsValidCounterStatus(items[i].FmtValue.CStatus)) {
                continue;
            }
            if (!std::isfinite(items[i].FmtValue.doubleValue)) {
                continue;
            }
            out.push_back(ArrayItem{items[i].szName ? items[i].szName : L"",
                                    items[i].FmtValue.doubleValue});
        }
        if (out.empty()) {
            error_ = L"no valid instances";
            return false;
        }
        error_.clear();
        return true;
    }

    void Close() {
        if (query_) {
            PdhCloseQuery(query_);
            query_ = nullptr;
        }
        counters_.clear();
    }

private:
    HQUERY query_ = nullptr;
    std::vector<HCOUNTER> counters_;
    std::wstring error_;
};

struct Group {
    LazyPdhQuery query;
    bool ready = false;
    std::wstring error;
    ULONGLONG retry_after = 0;
};

double GetMaxCpuMhz() {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    DWORD count = si.dwNumberOfProcessors;
    if (count == 0) {
        count = 1;
    }
    if (count > 1024) {
        count = 1024;
    }
    std::vector<PROCESSOR_POWER_INFORMATION> info(count);
    ULONG size = static_cast<ULONG>(sizeof(PROCESSOR_POWER_INFORMATION) * count);
    const LONG status =
        CallNtPowerInformation(ProcessorInformation, nullptr, 0, info.data(), size);
    if (status < 0) {
        return 0.0;
    }
    double max_mhz = 0.0;
    for (DWORD i = 0; i < count; ++i) {
        max_mhz = (std::max)(max_mhz, static_cast<double>(info[i].MaxMhz));
    }
    return max_mhz;
}

// Enumerate present PnP display DEVNODES, then read their installed driver key.
// This is registry/configuration access only, not a DXGI/device/vendor query.
// It excludes stale duplicate class keys left by old driver installations.
bool QueryRegistryVramTotalMb(double& out_mb, std::string& reason) {
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) {
        reason = "present display-device registry enumeration failed";
        return false;
    }
    std::vector<tm_gpu::AdapterCapacity> capacities;
    bool complete = true;
    for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof(device);
        if (!SetupDiEnumDeviceInfo(devices, index, &device)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS) complete = false;
            break;
        }
        // ROOT/remote/software display adapters have no physical dedicated VRAM.
        wchar_t enumerator[128]{};
        DWORD type = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_ENUMERATOR_NAME, &type,
                reinterpret_cast<BYTE*>(enumerator), sizeof(enumerator), nullptr)) {
            complete = false;
            continue;
        }
        if (_wcsicmp(enumerator, L"ROOT") == 0 || _wcsicmp(enumerator, L"SWD") == 0) continue;
        HKEY key = SetupDiOpenDevRegKey(devices, &device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) { complete = false; continue; }
        uint64_t bytes = 0;
        DWORD size = sizeof(bytes);
        type = 0;
        const LONG result = RegQueryValueExW(key, L"HardwareInformation.qwMemorySize", nullptr,
            &type, reinterpret_cast<BYTE*>(&bytes), &size);
        RegCloseKey(key);
        if (result != ERROR_SUCCESS || size != sizeof(bytes) ||
            (type != REG_QWORD && type != REG_BINARY) || bytes > (uint64_t(1) << 50)) {
            complete = false;
            continue;
        }
        // A published zero is legitimate for shared-memory iGPUs.
        capacities.push_back({device.DevInst, true, bytes});
    }
    SetupDiDestroyDeviceInfoList(devices);
    if (!complete || !tm_gpu::WholeMachineCapacityMiB(capacities, out_mb)) {
        reason = "complete dedicated VRAM capacity unavailable for present physical display devices";
        return false;
    }
    return true;
}
double ClampPercent(double value) {
    if (!std::isfinite(value)) {
        return 0.0;
    }
    return (std::max)(0.0, (std::min)(100.0, value));
}

} // namespace

struct SensorCollector::Impl {
    bool hwinfo_shared_memory = false;
    Group cpu_load;
    Group cpu_freq;
    // Separate permissions, shared implementation. In particular both paths
    // must retire a counter whose Collect succeeds but format reads fail.
    struct LoadSource {
        tm_gpu::Subscription demand;
        CPdhGPUUsage query;
        int result{tm_gpu::Idle};
        void Sample(tm_gpu::Mode mode) {
            demand.Select(mode);
            result = query.Sample(demand);
        }
        void FinishWarmup() {
            if (result == tm_gpu::Warming) result = query.Sample(demand);
        }
    } all_gpu, active_gpu;
    Group gpu_mem;
    Group disk;
    Group thermal;

    bool max_cpu_mhz_attempted = false;
    double max_cpu_mhz = 0.0;
    bool vram_capacity_attempted = false;
    bool vram_capacity_valid = false;
    ULONGLONG vram_capacity_tick = 0;
    double vram_capacity_mb = 0;
    std::string vram_capacity_reason;

    void CloseGroup(Group& group) {
        group.query.Close();
        group.ready = false;
        group.error.clear();
        group.retry_after = 0;
    }

    void ReleaseAll() {
        CloseGroup(cpu_load);
        CloseGroup(cpu_freq);
        all_gpu.Sample(tm_gpu::Mode::Idle);
        active_gpu.Sample(tm_gpu::Mode::Idle);
        CloseGroup(gpu_mem);
        CloseGroup(disk);
        CloseGroup(thermal);
        max_cpu_mhz_attempted = false;
        max_cpu_mhz = 0;
        vram_capacity_attempted = false;
        vram_capacity_reason.clear();
    }

    bool OpenCpuLoad() {
        if (GetTickCount64() < cpu_load.retry_after) return false;
        cpu_load.error.clear();
        if (cpu_load.query.Open({kCpuLoadUtility})) {
            cpu_load.ready = true;
            return true;
        }
        const std::wstring utility_error = cpu_load.query.Error();
        if (cpu_load.query.Open({kCpuLoadTime})) {
            cpu_load.ready = true;
            return true;
        }
        cpu_load.error = L"CPU load query unavailable: " + utility_error + L"; " +
                         cpu_load.query.Error();
        cpu_load.ready = false;
        cpu_load.retry_after = GetTickCount64() + 5000;
        return false;
    }

    bool OpenSimple(Group& group, const std::vector<std::wstring>& paths) {
        if (GetTickCount64() < group.retry_after) return false;
        group.error.clear();
        if (!group.query.Open(paths)) {
            group.error = L"PDH query unavailable: " + group.query.Error();
            group.ready = false;
            group.retry_after = GetTickCount64() + 5000;
            return false;
        }
        group.ready = true;
        return true;
    }

    double MaxCpuMhz() {
        if (!max_cpu_mhz_attempted) {
            max_cpu_mhz_attempted = true;
            max_cpu_mhz = GetMaxCpuMhz();
        }
        return max_cpu_mhz;
    }

    std::vector<MetricResult> Collect(const std::vector<std::string>& metrics);
};

namespace {

MetricResult MakeUnavailable(const std::string& metric, const std::string& provider,
                             const std::string& unit, const std::string& status,
                             const std::string& reason, int64_t ts) {
    MetricResult r;
    r.metric = metric;
    r.valid = false;
    r.unit = unit;
    r.provider = provider;
    r.status = status;
    r.reason = reason;
    r.timestamp_ms = ts;
    return r;
}

MetricResult MakeOk(const std::string& metric, double value, const std::string& unit,
                    const std::string& provider, int64_t ts) {
    MetricResult r;
    r.metric = metric;
    r.valid = true;
    r.value = value;
    r.unit = unit;
    r.provider = provider;
    r.status = "ok";
    r.timestamp_ms = ts;
    return r;
}

std::string GroupFailureReason(const std::wstring& error, const char* fallback) {
    const std::string text = WideToUtf8(error);
    return text.empty() ? std::string(fallback) : text;
}

} // namespace

std::vector<MetricResult> SensorCollector::Impl::Collect(const std::vector<std::string>& metrics) {
    bool need_cpu_load = false;
    bool need_cpu_freq = false;
    bool need_gpu_load = false;
    bool need_active_gpu = false;
    bool need_gpu_mem = false;
    bool need_disk = false;
    bool need_thermal = false;
    for (const auto& metric : metrics) {
        if (metric == "cpu.load_percent") need_cpu_load = true;
        else if (metric == "cpu.frequency_mhz") need_cpu_freq = true;
        else if (metric == "gpu.load_percent") need_gpu_load = true;
        else if (metric == "gpu.active_load_percent") need_active_gpu = true;
        else if (metric == "gpu.vram_used_mb") need_gpu_mem = true;
        else if (metric == "disk.usage_percent" || metric == "disk.read_bytes_per_sec" ||
                 metric == "disk.write_bytes_per_sec") need_disk = true;
        else if (metric == "thermal.acpi_zone_max_c") need_thermal = true;
    }

    if (!need_cpu_load) CloseGroup(cpu_load);
    if (!need_cpu_freq) CloseGroup(cpu_freq);
    if (!need_gpu_mem) CloseGroup(gpu_mem);
    if (!need_disk) CloseGroup(disk);
    if (!need_thermal) CloseGroup(thermal);

    std::vector<Group*> warmed;
    if (need_cpu_load && !cpu_load.ready) {
        if (OpenCpuLoad()) warmed.push_back(&cpu_load);
    }
    if (need_cpu_freq && !cpu_freq.ready) {
        if (OpenSimple(cpu_freq, {kCpuFreqPath})) warmed.push_back(&cpu_freq);
    }
    if (need_gpu_mem && !gpu_mem.ready) {
        if (OpenSimple(gpu_mem, {kGpuMemoryPath})) warmed.push_back(&gpu_mem);
    }
    if (need_disk && !disk.ready) {
        if (OpenSimple(disk, {kDiskIdlePath, kDiskReadPath, kDiskWritePath})) warmed.push_back(&disk);
    }
    if (need_thermal && !thermal.ready) {
        if (OpenSimple(thermal, {kThermalPath})) warmed.push_back(&thermal);
    }

    all_gpu.Sample(need_gpu_load ? tm_gpu::Mode::All : tm_gpu::Mode::Idle);
    active_gpu.Sample(need_active_gpu ? tm_gpu::Mode::Automatic : tm_gpu::Mode::Idle);
    if (!warmed.empty() || active_gpu.result == tm_gpu::Warming || all_gpu.result == tm_gpu::Warming) {
        // First PDH sample after adding a rate counter is not valid; prime all
        // newly opened queries, wait once, then take the second sample below.
        for (Group* group : warmed) {
            if (!group->query.Collect()) {
                group->error = L"PDH warm-up failed: " + group->query.Error();
                group->query.Close();
                group->ready = false;
                group->retry_after = GetTickCount64() + 5000;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kWarmupMs));
        // Recheck the physical route after the wait before reading the delta.
        all_gpu.FinishWarmup();
        active_gpu.FinishWarmup();
    }

    auto refresh = [](Group& group) {
        if (!group.ready) {
            return;
        }
        if (!group.query.Collect()) {
            group.error = L"PDH collect failed: " + group.query.Error();
            group.query.Close();
            group.ready = false;
            group.retry_after = GetTickCount64() + 5000;
        }
    };
    refresh(cpu_load);
    refresh(cpu_freq);
    refresh(gpu_mem);
    refresh(disk);
    refresh(thermal);

    const int64_t ts = NowEpochMs();
    std::vector<unsigned char> hwinfo_bytes;
    std::string hwinfo_error;
    bool need_hwinfo = false;
    for (const auto& metric : metrics) {
        if (metric == "cpu.temperature_c" || metric == "cpu.power_w" ||
            metric == "gpu.temperature_c" || metric == "gpu.power_w" ||
            metric == "disk.temperature_c") need_hwinfo = true;
    }
    if (need_hwinfo && hwinfo_shared_memory) hwinfo::ReadExisting(hwinfo_bytes, hwinfo_error);
    std::vector<MetricResult> results;
    results.reserve(metrics.size());

    for (const auto& metric : metrics) {
        const MetricInfo* info = FindMetricInfo(metric);
        if (!info) {
            results.push_back(MakeUnavailable(metric, "none", "", "unknown_query",
                                              "unknown metric '" + metric + "'", ts));
            continue;
        }
        if (metric == "cpu.temperature_c" || metric == "cpu.power_w" ||
            metric == "gpu.temperature_c" || metric == "gpu.power_w" ||
            metric == "disk.temperature_c") {
            if (!hwinfo_shared_memory)
                results.push_back(MakeUnavailable(metric, "none", info->unit, "unavailable",
                    "passive HWiNFO shared memory provider is disabled; explicit opt-in required", ts));
            else if (hwinfo_bytes.empty())
                results.push_back(hwinfo::Failure(metric, hwinfo_error, ts));
            else
                results.push_back(hwinfo::Select(hwinfo_bytes, metric, ts));
            continue;
        }

        if (metric == "cpu.load_percent") {
            if (!cpu_load.ready) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  GroupFailureReason(cpu_load.error, "CPU load query unavailable"), ts));
                continue;
            }
            double value = 0.0;
            if (!cpu_load.query.ReadDouble(0, value)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  WideToUtf8(cpu_load.query.Error()), ts));
                continue;
            }
            results.push_back(MakeOk(metric, ClampPercent(value), info->unit, info->provider, ts));
            continue;
        }

        if (metric == "cpu.frequency_mhz") {
            if (!cpu_freq.ready) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  GroupFailureReason(cpu_freq.error, "CPU frequency query unavailable"), ts));
                continue;
            }
            const double max_mhz = MaxCpuMhz();
            if (max_mhz <= 0.0) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                    "CallNtPowerInformation(ProcessorInformation) did not report MaxMhz", ts));
                continue;
            }
            double performance = 0.0;
            if (!cpu_freq.query.ReadDouble(0, performance)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  WideToUtf8(cpu_freq.query.Error()), ts));
                continue;
            }
            const double mhz = (std::max)(0.0, performance / 100.0 * max_mhz);
            results.push_back(MakeOk(metric, mhz, info->unit, info->provider, ts));
            continue;
        }

        if (metric == "gpu.active_load_percent" || metric == "gpu.load_percent") {
            const auto& source = metric == "gpu.active_load_percent" ? active_gpu : all_gpu;
            if (source.result >= 0)
                results.push_back(MakeOk(metric, source.query.LastLoad(), info->unit, info->provider, ts));
            else {
                const char* reason = source.result == tm_gpu::Protected ? "display_unconfirmed" :
                                     source.result == tm_gpu::Battery ? "power_saving" :
                                     source.result == tm_gpu::Retry ? "display_retry" :
                                     source.result == tm_gpu::Warming ? "warming" : "counter_unavailable";
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable", reason, ts));
            }
            continue;
        }

        if (metric == "gpu.vram_used_mb") {
            if (!gpu_mem.ready) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  GroupFailureReason(gpu_mem.error, "GPU memory query unavailable"), ts));
                continue;
            }
            std::vector<LazyPdhQuery::ArrayItem> items;
            if (!gpu_mem.query.ReadArray(0, items)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  WideToUtf8(gpu_mem.query.Error()), ts));
                continue;
            }
            double bytes = 0.0;
            if (!tm_gpu::DedicatedBytes(items,
                    [](const LazyPdhQuery::ArrayItem& item) -> const std::wstring& { return item.instance; }, bytes)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                    "invalid or duplicate physical GPU memory identities", ts));
                continue;
            }
            results.push_back(MakeOk(metric, bytes / 1048576.0, info->unit, info->provider, ts));
            continue;
        }

        if (metric == "gpu.vram_total_mb") {
            const ULONGLONG now = GetTickCount64();
            if (!vram_capacity_attempted || now - vram_capacity_tick >= 30000) {
                vram_capacity_attempted = true;
                vram_capacity_tick = now;
                vram_capacity_reason.clear();
                vram_capacity_valid = QueryRegistryVramTotalMb(vram_capacity_mb, vram_capacity_reason);
            }
            if (!vram_capacity_valid) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable", vram_capacity_reason, ts));
                continue;
            }
            results.push_back(MakeOk(metric, vram_capacity_mb, info->unit, info->provider, ts));
            continue;
        }

        if (metric == "memory.used_percent" || metric == "memory.used_mb" ||
            metric == "memory.total_mb" || metric == "memory.committed_mb") {
            if (metric == "memory.committed_mb") {
                PERFORMANCE_INFORMATION pi{};
                pi.cb = sizeof(pi);
                if (!K32GetPerformanceInfo(&pi, sizeof(pi))) {
                    results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                        "GetPerformanceInfo failed: " + std::to_string(static_cast<unsigned long>(GetLastError())), ts));
                    continue;
                }
                const double bytes = static_cast<double>(pi.CommitTotal) * static_cast<double>(pi.PageSize);
                results.push_back(MakeOk(metric, bytes / 1048576.0, info->unit, info->provider, ts));
                continue;
            }
            MEMORYSTATUSEX ms{};
            ms.dwLength = sizeof(ms);
            if (!GlobalMemoryStatusEx(&ms)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                    "GlobalMemoryStatusEx failed: " + std::to_string(static_cast<unsigned long>(GetLastError())), ts));
                continue;
            }
            if (metric == "memory.used_percent") {
                results.push_back(MakeOk(metric, ClampPercent(static_cast<double>(ms.dwMemoryLoad)),
                                         info->unit, info->provider, ts));
            } else if (metric == "memory.total_mb") {
                results.push_back(MakeOk(metric, static_cast<double>(ms.ullTotalPhys) / 1048576.0,
                                         info->unit, info->provider, ts));
            } else {
                const double used = static_cast<double>(ms.ullTotalPhys - ms.ullAvailPhys);
                results.push_back(MakeOk(metric, used / 1048576.0, info->unit, info->provider, ts));
            }
            continue;
        }

        if (metric == "disk.usage_percent" || metric == "disk.read_bytes_per_sec" ||
            metric == "disk.write_bytes_per_sec") {
            if (!disk.ready) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  GroupFailureReason(disk.error, "Disk query unavailable"), ts));
                continue;
            }
            const size_t counter_index =
                (metric == "disk.usage_percent") ? 0 : (metric == "disk.read_bytes_per_sec" ? 1 : 2);
            double value = 0.0;
            if (!disk.query.ReadDouble(counter_index, value)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  WideToUtf8(disk.query.Error()), ts));
                continue;
            }
            if (metric == "disk.usage_percent") {
                const double idle = (std::max)(0.0, (std::min)(100.0, value));
                results.push_back(MakeOk(metric, ClampPercent(100.0 - idle), info->unit, info->provider, ts));
            } else {
                results.push_back(MakeOk(metric, (std::max)(0.0, value), info->unit, info->provider, ts));
            }
            continue;
        }

        if (metric == "thermal.acpi_zone_max_c") {
            if (!thermal.ready) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  GroupFailureReason(thermal.error, "Thermal zone query unavailable"), ts));
                continue;
            }
            std::vector<LazyPdhQuery::ArrayItem> items;
            if (!thermal.query.ReadArray(0, items)) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  WideToUtf8(thermal.query.Error()), ts));
                continue;
            }
            bool have_value = false;
            double hottest_c = 0.0;
            for (const auto& item : items) {
                if (!(item.value > 0.0)) {
                    continue;
                }
                // PDH reports Thermal Zone Information\Temperature in Kelvin.
                const double celsius = item.value > 200.0 ? item.value - 273.15 : item.value;
                if (!have_value || celsius > hottest_c) {
                    hottest_c = celsius;
                    have_value = true;
                }
            }
            if (!have_value) {
                results.push_back(MakeUnavailable(metric, info->provider, info->unit, "unavailable",
                                                  "thermal zone instances reported no positive value", ts));
                continue;
            }
            results.push_back(MakeOk(metric, hottest_c, info->unit, info->provider, ts));
            continue;
        }

        // Catalog entry that is not handled above belongs to an unavailable metric.
        results.push_back(MakeUnavailable(metric, "none", info->unit, "unavailable",
                                          "metric has no safe collection implementation", ts));
    }
    return results;
}

SensorCollector::SensorCollector() : impl_(std::make_unique<Impl>()) {}

SensorCollector::~SensorCollector() = default;

std::vector<MetricResult> SensorCollector::Collect(const std::vector<std::string>& metrics) {
    return impl_->Collect(metrics);
}

void SensorCollector::ReleaseAll() {
    impl_->ReleaseAll();
}

void SensorCollector::SetHwinfoSharedMemoryEnabled(bool enabled) {
    impl_->hwinfo_shared_memory = enabled;
}

} // namespace tm_sensors

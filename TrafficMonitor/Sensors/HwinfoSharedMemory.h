#pragma once

// Independently implemented reader for the public HWiNFO Shared Memory v2
// layout, versions 1/2, revisions 0/1. No vendor library or code is bundled.
// https://www.hwinfo.com/forum/threads/shared-memory-interface-v2.1032/
// https://www.hwinfo.com/forum/threads/shared-memory-interface-v2-extension-to-support-utf-8-strings.8462/
// HWiNFO's own license/12-hour non-Pro publishing limit still applies. This
// reader only opens an EXISTING mapping; it never starts/configures HWiNFO.

#include "SensorCollector.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace tm_sensors::hwinfo {

constexpr wchar_t kMapping[] = L"Global\\HWiNFO_SENS_SM2";
constexpr wchar_t kMutex[] = L"Global\\HWiNFO_SM2_MUTEX";
constexpr uint32_t kActive = 0x48576953; // HWiS, as a little-endian DWORD
constexpr size_t kMaxBytes = 16 * 1024 * 1024;

struct Header {
    uint32_t signature{}, version{}, revision{};
    int64_t poll_seconds{};
    uint32_t sensor_offset{}, sensor_stride{}, sensors{};
    uint32_t reading_offset{}, reading_stride{}, readings{}, period_ms{};
};

template <class T>
inline T Scalar(const unsigned char* bytes, size_t offset) {
    T value{};
    std::memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

inline bool DecodeHeader(const unsigned char* bytes, size_t size, Header& h,
                         size_t& needed, std::string& error) {
    if (size < 44) { error = "truncated shared memory header"; return false; }
    h.signature = Scalar<uint32_t>(bytes, 0);
    h.version = Scalar<uint32_t>(bytes, 4);
    h.revision = Scalar<uint32_t>(bytes, 8);
    if (h.signature != kActive) { error = "HWiNFO shared memory is inactive"; return false; }
    if ((h.version != 1 && h.version != 2) || h.revision > 1) {
        error = "unsupported HWiNFO shared memory layout version/revision"; return false;
    }
    const size_t header_size = h.revision == 0 ? 44 : 48;
    if (size < header_size) { error = "truncated revision header"; return false; }
    h.poll_seconds = Scalar<int64_t>(bytes, 12);
    h.sensor_offset = Scalar<uint32_t>(bytes, 20);
    h.sensor_stride = Scalar<uint32_t>(bytes, 24);
    h.sensors = Scalar<uint32_t>(bytes, 28);
    h.reading_offset = Scalar<uint32_t>(bytes, 32);
    h.reading_stride = Scalar<uint32_t>(bytes, 36);
    h.readings = Scalar<uint32_t>(bytes, 40);
    h.period_ms = h.revision == 1 ? Scalar<uint32_t>(bytes, 44) : 2000;
    if (h.sensor_stride != (h.version == 1 ? 264u : 392u) ||
        h.reading_stride != (h.version == 1 ? 316u : 460u) ||
        h.sensors == 0 || h.sensors > 4096 || h.readings == 0 || h.readings > 65536 ||
        h.sensor_offset < header_size || h.reading_offset < header_size ||
        h.period_ms == 0 || h.period_ms > 60000) {
        error = "invalid HWiNFO section descriptors"; return false;
    }
    const uint64_t sensor_end = uint64_t(h.sensor_offset) + uint64_t(h.sensor_stride) * h.sensors;
    const uint64_t reading_end = uint64_t(h.reading_offset) + uint64_t(h.reading_stride) * h.readings;
    if (sensor_end > kMaxBytes || reading_end > kMaxBytes ||
        !(sensor_end <= h.reading_offset || reading_end <= h.sensor_offset)) {
        error = "out-of-range or overlapping HWiNFO sections"; return false;
    }
    needed = static_cast<size_t>((std::max)(sensor_end, reading_end));
    return true;
}

inline bool Text(const unsigned char* bytes, size_t offset, size_t capacity, std::string& value) {
    const auto* end = static_cast<const unsigned char*>(std::memchr(bytes + offset, 0, capacity));
    if (!end) return false;
    value.assign(reinterpret_cast<const char*>(bytes + offset), static_cast<size_t>(end - bytes - offset));
    return true;
}

inline MetricResult Failure(const std::string& metric, const std::string& reason, int64_t now,
                            const char* status = "unavailable") {
    MetricResult result;
    result.metric = metric;
    result.provider = "hwinfo-shared-memory";
    result.unit = metric.find("temperature") != std::string::npos ? "degC" : "W";
    result.reason = reason;
    result.status = status;
    result.timestamp_ms = now;
    return result;
}

inline MetricResult Select(const std::vector<unsigned char>& bytes, const std::string& metric,
                           int64_t now) {
    Header h;
    size_t needed = 0;
    std::string error;
    if (!DecodeHeader(bytes.data(), bytes.size(), h, needed, error) || needed > bytes.size())
        return Failure(metric, error.empty() ? "truncated shared memory sections" : error, now);
    // The public format has a GLOBAL poll timestamp, not a per-reading validity
    // flag/time. Reject a stopped publisher; never manufacture a fresh timestamp.
    const int64_t max_age = (std::min)(int64_t(15000), (std::max)(int64_t(5000), int64_t(h.period_ms) * 3 + 1000));
    if (h.poll_seconds <= 0 || h.poll_seconds > now / 1000 + 2 ||
        h.poll_seconds < (now - max_age) / 1000)
        return Failure(metric, "HWiNFO publisher timestamp is stale or invalid", now, "stale");
    const bool cpu = metric.rfind("cpu.", 0) == 0;
    const bool disk = metric == "disk.temperature_c";
    const bool temperature = metric.find("temperature") != std::string::npos;
    struct Candidate { int rank{}; double value{}; };
    std::map<std::pair<uint32_t, uint32_t>, Candidate> devices;
    for (uint32_t i = 0; i < h.readings; ++i) {
        const size_t offset = size_t(h.reading_offset) + size_t(i) * h.reading_stride;
        const uint32_t type = Scalar<uint32_t>(bytes.data(), offset);
        const uint32_t sensor = Scalar<uint32_t>(bytes.data(), offset + 4);
        if (sensor >= h.sensors) return Failure(metric, "invalid HWiNFO sensor index", now);
        if (type != (temperature ? 1u : 5u)) continue;
        const size_t group = size_t(h.sensor_offset) + size_t(sensor) * h.sensor_stride;
        std::string name, label, unit;
        if (!Text(bytes.data(), group + 8, 128, name) ||
            !Text(bytes.data(), offset + 12, 128, label) ||
            !Text(bytes.data(), offset + 268, 16, unit))
            return Failure(metric, "unterminated HWiNFO sensor text", now);
        if (disk) {
            if (name.rfind("S.M.A.R.T.", 0) != 0 && name.rfind("Drive:", 0) != 0 &&
                name.rfind("NVMe:", 0) != 0) continue;
        } else if (name.rfind(cpu ? "CPU" : "GPU", 0) != 0) continue;
        int rank = 0;
        if (disk) {
            if (label == "Drive Temperature") rank = 3;
            else if (label == "Composite Temperature") rank = 2;
        } else if (cpu && temperature) {
            if (label == "CPU Package") rank = 3;
            else if (label == "CPU (Tctl/Tdie)") rank = 2;
            else if (label == "CPU Die (average)") rank = 1;
        } else if (cpu) {
            if (label == "CPU Package Power") rank = 3;
            else if (label == "CPU PPT") rank = 1;
        } else if (temperature) {
            if (label == "GPU Temperature") rank = 3;
        } else {
            if (label == "Total Graphics Power") rank = 3;
            else if (label == "GPU Power") rank = 2;
            // GPU ASIC/chip power is deliberately excluded: it is not board power.
        }
        if (rank == 0) continue;
        double value = Scalar<double>(bytes.data(), offset + 284);
        if (temperature) {
            if (unit != "C" && unit != "degC" && unit != "\xB0" "C" && unit != "\xC2\xB0" "C")
                continue;
            if (!std::isfinite(value) || value < -50 || value > 150) continue;
        } else {
            if (unit == "mW") value /= 1000;
            else if (unit != "W") continue;
            if (!std::isfinite(value) || value < 0 || value > 5000) continue;
        }
        const auto identity = std::make_pair(Scalar<uint32_t>(bytes.data(), group),
                                             Scalar<uint32_t>(bytes.data(), group + 4));
        auto& candidate = devices[identity];
        if (rank > candidate.rank) candidate = Candidate{rank, value};
        else if (rank == candidate.rank && candidate.value != value)
            return Failure(metric, "ambiguous HWiNFO package/board readings", now);
    }
    if (devices.empty()) return Failure(metric, "no unambiguous published package/board reading", now);
    MetricResult result = Failure(metric, "", h.poll_seconds * 1000);
    result.valid = true;
    result.status = "ok";
    result.value = temperature ? -50.0 : 0.0;
    for (const auto& device : devices) {
        if (temperature) result.value = (std::max)(result.value, device.second.value);
        else result.value += device.second.value;
    }
    result.reason = disk ? "hottest published drive; global publisher timestamp" :
                    temperature ? "hottest published package/board; global publisher timestamp" :
                                  "sum of published package/board power; global publisher timestamp";
    return result;
}

// Mutex and mapping names are parameters solely for isolated synthetic tests.
// The product always uses the fixed local HWiNFO names above, never remote SHM.
inline bool ReadExisting(std::vector<unsigned char>& bytes, std::string& error,
                         const wchar_t* mapping_name = kMapping, const wchar_t* mutex_name = kMutex) {
    bytes.clear();
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, mapping_name);
    if (!mapping) { error = "HWiNFO shared memory absent or access denied (not started by this app)"; return false; }
    HANDLE mutex = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, mutex_name);
    if (!mutex) { CloseHandle(mapping); error = "HWiNFO snapshot mutex unavailable"; return false; }
    const DWORD wait = WaitForSingleObject(mutex, 20);
    if (wait != WAIT_OBJECT_0) {
        if (wait == WAIT_ABANDONED) ReleaseMutex(mutex);
        CloseHandle(mutex); CloseHandle(mapping);
        error = "HWiNFO snapshot busy or publisher abandoned"; return false;
    }
    const auto* prefix = static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 48));
    Header h;
    size_t needed = 0;
    bool ok = prefix && DecodeHeader(prefix, 48, h, needed, error);
    if (prefix) UnmapViewOfFile(prefix);
    const auto* data = ok ? static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, needed)) : nullptr;
    if (data) {
        try { bytes.assign(data, data + needed); }
        catch (...) { ok = false; error = "HWiNFO snapshot allocation failed"; }
        UnmapViewOfFile(data);
    }
    else if (ok) { ok = false; error = "HWiNFO section mapping is truncated or inaccessible"; }
    else if (error.empty()) error = "HWiNFO header mapping is inaccessible";
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    CloseHandle(mapping);
    return ok;
}

} // namespace tm_sensors::hwinfo

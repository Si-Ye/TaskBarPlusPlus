#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>
#include <cstdint>
#include <string_view>

// PDH GPU Engine instances contain a process prefix followed by an adapter LUID,
// physical-adapter index, and engine index. Only process instances of the SAME
// physical engine may be added together. Engine types ("3D", "Copy", ...) are
// labels, not globally unique engine identities.
namespace tm_gpu {

struct AdapterCapacity {
    uint32_t present_device_id;
    bool known;
    uint64_t bytes;
};

inline bool WholeMachineCapacityMiB(const std::vector<AdapterCapacity>& devices, double& mib) {
    if (devices.empty()) return false;
    std::map<uint32_t, uint64_t> unique;
    uint64_t bytes = 0;
    for (const auto& device : devices) {
        if (!device.known || device.bytes > (uint64_t(1) << 50) ||
            !unique.emplace(device.present_device_id, device.bytes).second) return false;
        if (UINT64_MAX - bytes < device.bytes) return false;
        bytes += device.bytes;
    }
    if (bytes == 0) return false;
    mib = static_cast<double>(bytes) / 1048576.0;
    return true;
}

inline bool AdapterIdentity(const std::wstring& instance, std::wstring& identity) {
    const auto luid = instance.find(L"luid_");
    const auto phys = instance.find(L"_phys_", luid);
    if (luid == std::wstring::npos || phys == std::wstring::npos || phys <= luid + 5 ||
        phys + 6 >= instance.size()) return false;
    identity = instance.substr(luid);
    return true;
}

template <class Items, class Name>
bool DedicatedBytes(const Items& items, Name name, double& bytes) {
    std::map<std::wstring, double> adapters;
    for (const auto& item : items) {
        const std::wstring& instance = name(item);
        if (instance == L"_Total") continue;
        std::wstring identity;
        if (!AdapterIdentity(instance, identity) || !std::isfinite(item.value) || item.value < 0)
            return false;
        if (!adapters.emplace(identity, item.value).second) return false;
    }
    if (adapters.empty()) return false;
    bytes = 0;
    for (const auto& adapter : adapters) bytes += adapter.second;
    return std::isfinite(bytes);
}

inline bool EngineIdentity(const std::wstring& instance, std::wstring& identity) {
    const auto luid = instance.find(L"luid_");
    const auto phys = instance.find(L"_phys_", luid);
    const auto engine = instance.find(L"_eng_", phys);
    const auto type = instance.find(L"_engtype_", engine);
    if (luid == std::wstring::npos || phys == std::wstring::npos ||
        engine == std::wstring::npos || type == std::wstring::npos ||
        phys <= luid + 5 || engine <= phys + 6 || type <= engine + 5) {
        return false;
    }
    identity = instance.substr(luid, type - luid);
    return true;
}

inline bool MatchesAdapter(std::wstring_view identity, uint64_t luid) {
    if (identity.substr(0, 5) != L"luid_") return false;
    identity.remove_prefix(5);
    uint64_t parsed = 0;
    for (int part = 0; part < 2; ++part) {
        if (identity.size() < 4 || identity[0] != L'0' || (identity[1] != L'x' && identity[1] != L'X'))
            return false;
        identity.remove_prefix(2);
        auto n = identity.find(L'_');
        if (!n || n > 8) return false;
        uint32_t half = 0;
        for (auto c : identity.substr(0, n)) {
            int digit = c >= L'0' && c <= L'9' ? c - L'0' :
                        c >= L'a' && c <= L'f' ? c - L'a' + 10 :
                        c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
            if (digit < 0) return false;
            half = (half << 4) | static_cast<uint32_t>(digit);
        }
        parsed = (parsed << 32) | half;
        identity.remove_prefix(n + 1);
    }
    return parsed == luid && identity.substr(0, 5) == L"phys_";
}

template <class Items, class Name>
bool BusiestEngine(const Items& items, Name name, double& usage, uint64_t adapter = 0) {
    std::map<std::wstring, double> engines;
    for (const auto& item : items) {
        if (!std::isfinite(item.value) || item.value < 0.0) continue;
        std::wstring identity;
        if (!EngineIdentity(name(item), identity)) continue;
        if (adapter && !MatchesAdapter(identity, adapter)) continue;
        engines[identity] += item.value;
    }
    if (engines.empty()) return false;
    usage = 0.0;
    for (const auto& engine : engines) usage = (std::max)(usage, engine.second);
    usage = (std::min)(usage, 100.0);
    return true;
}

} // namespace tm_gpu

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "GpuPolicy.h"
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#pragma comment(lib, "cfgmgr32.lib")

namespace tm_gpu {
namespace {
uint64_t Tag(LUID id)
{
    return (uint64_t(static_cast<DWORD>(id.HighPart)) << 32) | id.LowPart;
}

bool PhysicalOutput(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology)
{
    switch (technology)
    {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
        return true;
    default: return false;
    }
}

// Read only the existing display configuration and PnP metadata. No device
// handles, DXGI enumeration, vendor API, wake-up request or cached permission.
Route CheckDevice(const DISPLAYCONFIG_PATH_TARGET_INFO& target, DisplayEvidence evidence)
{
    DISPLAYCONFIG_ADAPTER_NAME name{};
    name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME, sizeof(name), target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return {0, Retry};
    WCHAR connected[MAX_DEVICE_ID_LEN]{};
    DEVPROPTYPE type{};
    ULONG bytes = sizeof(connected);
    if (CM_Get_Device_Interface_PropertyW(name.adapterDevicePath, &DEVPKEY_Device_InstanceId,
            &type, reinterpret_cast<PBYTE>(connected), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING || bytes > sizeof(connected) || bytes < 2 * sizeof(WCHAR) ||
        connected[bytes / sizeof(WCHAR) - 1] != 0) return {0, Retry};
    if (_wcsnicmp(connected, L"PCI\\", 4)) return {};

    // A wildcard GPU counter is not allowed in automatic mode if another
    // PCI adapter might be asleep. ROOT and SWD software displays do not
    // count as PCI GPUs. Unrecognised enumerators and overflow fail closed.
    WCHAR ids[4096]{};
    constexpr WCHAR display[] = L"{4d36e968-e325-11ce-bfc1-08002be10318}";
    if (CM_Get_Device_ID_ListW(display, ids, _countof(ids),
            CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS) return {0, Retry};
    int count = 0;
    for (const WCHAR* id = ids; *id; id += wcslen(id) + 1)
    {
        if (!_wcsnicmp(id, L"ROOT\\", 5) || !_wcsnicmp(id, L"SWD\\", 4)) continue;
        if (_wcsnicmp(id, L"PCI\\", 4)) return {};
        ++count;
        if (!_wcsicmp(id, connected)) evidence.matches = true;
    }
    evidence.singleAdapter = count == 1;
    if (count > 1) return {};
    if (!evidence.singleAdapter || !evidence.matches) return {0, Retry};

    DEVINST node{};
    CM_POWER_DATA data{};
    bytes = sizeof(data);
    if (CM_Locate_DevNodeW(&node, connected, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_PowerData, &type,
            reinterpret_cast<PBYTE>(&data), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_BINARY || bytes < sizeof(data) || data.PD_Size < sizeof(data))
        return {0, Retry};
    evidence.powered = data.PD_MostRecentPowerState == PowerDeviceD0;
    return evidence.Decide();
}
}

Route ActiveDisplay()
{
    SYSTEM_POWER_STATUS power{};
    const bool available = GetSystemPowerStatus(&power) != FALSE;
    if (int block = PowerBlock(available, power.ACLineStatus, power.SystemStatusFlag))
        return {0, block};
    if (GetSystemMetrics(SM_REMOTESESSION)) return {};

    // Fixed bounds avoid allocating in the sampling loop. A changing or
    // larger topology simply yields no reading until it can be confirmed.
    DISPLAYCONFIG_PATH_INFO paths[16]{};
    DISPLAYCONFIG_MODE_INFO modes[64]{};
    UINT32 count = _countof(paths), modeCount = _countof(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths, &modeCount, modes, nullptr) != ERROR_SUCCESS ||
        count == 0) return {0, Retry};

    DisplayEvidence evidence;
    for (UINT32 i = 0; i < count; ++i)
    {
        const auto& p = paths[i];
        const auto& t = p.targetInfo;
        if (i && Tag(t.adapterId) != evidence.target) return {};
        evidence.source = Tag(p.sourceInfo.adapterId);
        evidence.target = Tag(t.adapterId);
        evidence.active = (p.flags & DISPLAYCONFIG_PATH_ACTIVE) &&
                          (p.sourceInfo.statusFlags & DISPLAYCONFIG_SOURCE_IN_USE) &&
                          (t.statusFlags & DISPLAYCONFIG_TARGET_IN_USE);
        evidence.connected = t.targetAvailable != FALSE;
        evidence.physical = PhysicalOutput(t.outputTechnology);
        evidence.forced = (t.statusFlags & (DISPLAYCONFIG_TARGET_FORCED_AVAILABILITY_BOOT |
                           DISPLAYCONFIG_TARGET_FORCED_AVAILABILITY_PATH |
                           DISPLAYCONFIG_TARGET_FORCED_AVAILABILITY_SYSTEM)) != 0;
        if (!evidence.physical || evidence.forced || evidence.source != evidence.target) return {};
        if (!evidence.active || !evidence.connected || !evidence.target) return {0, Retry};
    }
    return CheckDevice(paths[0].targetInfo, evidence);
}
} // namespace tm_gpu

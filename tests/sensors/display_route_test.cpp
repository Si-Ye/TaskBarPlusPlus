// Exercise the real Win32 adapter matching implementation with local test
// functions in this single translation unit. No device is opened or queried.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
// Declarations only. The production translation unit below instantiates
// these GUIDs once through initguid.h.
#include <devpkey.h>
#include <algorithm>
#include <string>
#include <vector>
#include "test_harness.h"

namespace fixture {
constexpr wchar_t identity[] = L"PCI\\VEN_TEST&DEV_TEST\\1";
constexpr uint64_t luid = 0x123400000042ull;
struct Inputs {
    bool powerKnown{true}, remote{}, connected{true}, active{true};
    BYTE ac{1}, saving{};
    LONG topologyError{}, nameError{};
    bool instanceError{}, listError{}, propertyError{}, mismatch{}, otherRelay{};
    DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology{DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED};
    DWORD extraFlags{};
    bool differentSource{}, twoPaths{}, secondAdapter{}, secondGpu{}, unknownEnumerator{}, missingPci{};
    DEVICE_POWER_STATE reported{PowerDeviceD0};
    int routes{}, devices{}, powerQueries{};
} current;

BOOL power(LPSYSTEM_POWER_STATUS data) {
    data->ACLineStatus = current.ac;
    data->SystemStatusFlag = current.saving;
    return current.powerKnown;
}
int metric(int index) { return index==SM_REMOTESESSION && current.remote; }
LONG paths(UINT32 flags, UINT32* size, DISPLAYCONFIG_PATH_INFO* values, UINT32*,
           DISPLAYCONFIG_MODE_INFO*, DISPLAYCONFIG_TOPOLOGY_ID*) {
    ++current.routes;
    if (flags!=QDC_ONLY_ACTIVE_PATHS || *size<2) return ERROR_INVALID_PARAMETER;
    if (current.topologyError) return current.topologyError;
    *size=current.twoPaths ? 2 : 1;
    for (UINT32 i=0;i<*size;++i) {
        auto& path=values[i];
        path.flags=current.active ? DISPLAYCONFIG_PATH_ACTIVE : 0;
        path.targetInfo.adapterId={0x42u + ((i && current.secondAdapter) ? 1u : 0u), 0x1234};
        path.sourceInfo.adapterId=path.targetInfo.adapterId;
        if (current.differentSource) ++path.sourceInfo.adapterId.LowPart;
        path.sourceInfo.statusFlags=DISPLAYCONFIG_SOURCE_IN_USE;
        path.targetInfo.statusFlags=DISPLAYCONFIG_TARGET_IN_USE | current.extraFlags;
        path.targetInfo.targetAvailable=current.connected;
        path.targetInfo.outputTechnology=current.technology;
    }
    return ERROR_SUCCESS;
}
LONG info(DISPLAYCONFIG_DEVICE_INFO_HEADER* header) {
    ++current.devices;
    if (header->type!=DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME ||
        header->size!=sizeof(DISPLAYCONFIG_ADAPTER_NAME) || header->adapterId.LowPart!=0x42)
        return ERROR_INVALID_PARAMETER;
    if (current.nameError) return current.nameError;
    wcscpy_s(reinterpret_cast<DISPLAYCONFIG_ADAPTER_NAME*>(header)->adapterDevicePath,L"synthetic");
    return ERROR_SUCCESS;
}
CONFIGRET instance(PCWSTR path,const DEVPROPKEY* key,DEVPROPTYPE* type,PBYTE result,PULONG bytes,ULONG) {
    if (current.instanceError || wcscmp(path,L"synthetic") || key->pid!=DEVPKEY_Device_InstanceId.pid)
        return CR_FAILURE;
    const auto* value=current.otherRelay ? L"ROOT\\VIRTUAL" : identity;
    const auto size=(wcslen(value)+1)*sizeof(WCHAR);
    if (*bytes<size) return CR_BUFFER_SMALL;
    *type=DEVPROP_TYPE_STRING;
    *bytes=static_cast<ULONG>(size);
    memcpy(result,value,size);
    return CR_SUCCESS;
}
CONFIGRET devices(PCWSTR cls,PWCHAR dest,ULONG count,ULONG flags) {
    if (current.listError || !cls || flags!=(CM_GETIDLIST_FILTER_CLASS|CM_GETIDLIST_FILTER_PRESENT))
        return CR_FAILURE;
    std::vector<std::wstring> instances{L"ROOT\\SOFTWARE",L"SWD\\VIRTUAL"};
    if (!current.missingPci) instances.emplace_back(current.mismatch ? L"PCI\\UNRELATED" : identity);
    if (current.secondGpu) instances.emplace_back(L"PCI\\SECOND");
    if (current.unknownEnumerator) instances.emplace_back(L"UNKNOWN\\ADAPTER");
    size_t index=0;
    for (const auto& name : instances) {
        if (index+name.size()+2>count) return CR_BUFFER_SMALL;
        std::copy(name.begin(),name.end(),dest+index);
        index+=name.size();
        dest[index++]=0;
    }
    dest[index]=0;
    return CR_SUCCESS;
}
CONFIGRET locate(PDEVINST node,PCWSTR device,ULONG) {
    if (wcscmp(device,identity)) return CR_FAILURE;
    *node=42;
    return CR_SUCCESS;
}
CONFIGRET property(DEVINST node,const DEVPROPKEY* key,DEVPROPTYPE* type,PBYTE result,PULONG bytes,ULONG) {
    ++current.powerQueries;
    if (current.propertyError || node!=42 || key->pid!=DEVPKEY_Device_PowerData.pid ||
        *bytes<sizeof(CM_POWER_DATA)) return CR_FAILURE;
    CM_POWER_DATA data{};
    data.PD_Size=sizeof(data);
    data.PD_MostRecentPowerState=current.reported;
    *type=DEVPROP_TYPE_BINARY;
    *bytes=sizeof(data);
    memcpy(result,&data,sizeof(data));
    return CR_SUCCESS;
}
}

#define GetSystemPowerStatus fixture::power
#define GetSystemMetrics fixture::metric
#define QueryDisplayConfig fixture::paths
#define DisplayConfigGetDeviceInfo fixture::info
#define CM_Get_Device_Interface_PropertyW fixture::instance
#define CM_Get_Device_ID_ListW fixture::devices
#define CM_Locate_DevNodeW fixture::locate
#define CM_Get_DevNode_PropertyW fixture::property
#include "../../TrafficMonitor/PdhHardwareQuery/ActiveDisplay.cpp"

namespace {
using fixture::current;
void GoodOutputs() {
    current={};
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().adapter,fixture::luid);
    current.twoPaths=true;
    current.technology=DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().adapter,fixture::luid);
    TM_CHECK_EQ(current.powerQueries,2);
}
void GuardPower() {
    for (BYTE line : {BYTE(0),BYTE(255)}) {
        current={};
        current.ac=line;
        auto answer=tm_gpu::ActiveDisplay();
        TM_CHECK(!answer.adapter);
        TM_CHECK_EQ(answer.reason,line==0 ? tm_gpu::Battery : tm_gpu::Retry);
        TM_CHECK_EQ(current.routes,0);
    }
    current={};current.saving=1;
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().reason,tm_gpu::Battery);
    TM_CHECK_EQ(current.routes,0);
    current={};current.powerKnown=false;
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().reason,tm_gpu::Retry);
    TM_CHECK_EQ(current.routes,0);
    for (auto state : {PowerDeviceUnspecified,PowerDeviceD1,PowerDeviceD2,PowerDeviceD3}) {
        current={};current.reported=state;
        auto blocked=tm_gpu::ActiveDisplay();
        TM_CHECK(!blocked.adapter && blocked.reason==tm_gpu::Protected);
    }
}
void RejectIndirectOrPartialRoutes() {
    using fixture::Inputs;
    for (auto field : {&Inputs::differentSource,&Inputs::remote,&Inputs::secondAdapter,&Inputs::secondGpu,
                       &Inputs::unknownEnumerator,&Inputs::otherRelay}) {
        current={};current.twoPaths=true;current.*field=true;
        auto blocked=tm_gpu::ActiveDisplay();
        TM_CHECK(!blocked.adapter && blocked.reason==tm_gpu::Protected);
        TM_CHECK_EQ(current.powerQueries,0);
    }
    for (auto tech : {DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST,DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL,
                      DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED,DISPLAYCONFIG_OUTPUT_TECHNOLOGY_OTHER}) {
        current={};current.technology=tech;
        TM_CHECK(!tm_gpu::ActiveDisplay().adapter);TM_CHECK_EQ(current.devices,0);
    }
    current={};current.extraFlags=DISPLAYCONFIG_TARGET_FORCED_AVAILABILITY_PATH;
    TM_CHECK(!tm_gpu::ActiveDisplay().adapter);TM_CHECK_EQ(current.devices,0);
}
void RecoveryFromMetadataFailure() {
    using fixture::Inputs;
    for (auto field : {&Inputs::mismatch,&Inputs::missingPci,&Inputs::listError,&Inputs::propertyError,
                       &Inputs::instanceError,&Inputs::connected,&Inputs::active}) {
        current={};current.*field=!(current.*field);
        auto denied=tm_gpu::ActiveDisplay();
        TM_CHECK(!denied.adapter && denied.reason==tm_gpu::Retry);
        current.*field=!(current.*field);
        TM_CHECK_EQ(tm_gpu::ActiveDisplay().adapter,fixture::luid);
    }
    current={};current.topologyError=ERROR_INSUFFICIENT_BUFFER;
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().reason,tm_gpu::Retry);
    current={};current.nameError=ERROR_NOT_FOUND;
    TM_CHECK_EQ(tm_gpu::ActiveDisplay().reason,tm_gpu::Retry);
}
}
int main() {
    tm_test::RunAll({{"GoodOutputs",GoodOutputs},{"GuardPower",GuardPower},
                     {"RejectIndirectOrPartialRoutes",RejectIndirectOrPartialRoutes},
                     {"RecoveryFromMetadataFailure",RecoveryFromMetadataFailure}}, "Synthetic Windows routes");
    return tm_test::FailureCount() ? 1 : 0;
}

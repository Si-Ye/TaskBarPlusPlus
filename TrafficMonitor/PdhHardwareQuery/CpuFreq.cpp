#include "stdafx.h"
#include "CpuFreq.h"
#include <powerbase.h>
#include <sysinfoapi.h>


///////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////

typedef struct _PROCESSOR_POWER_INFORMATION {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} PROCESSOR_POWER_INFORMATION, * PPROCESSOR_POWER_INFORMATION;

CPdhCpuFreq::CPdhCpuFreq()
    : CPdhQuery(_T("\\Processor Information(_Total)\\% Processor Performance"))
{
    //不在构造时查询PDH或CPU最大频率
}

void CPdhCpuFreq::QueryMaxCpuFreq()
{
    max_cpu_freq = 0;
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors == 0)
        return;
    auto ppInfo = std::vector<PROCESSOR_POWER_INFORMATION>(si.dwNumberOfProcessors);
    auto status = CallNtPowerInformation(POWER_INFORMATION_LEVEL::ProcessorInformation,
        NULL, 0, &ppInfo[0], sizeof(PROCESSOR_POWER_INFORMATION) * ppInfo.size());
    if (status != 0)
        return;
    for (size_t i = 0; i < ppInfo.size(); i++)
    {
        max_cpu_freq = max(max_cpu_freq, ppInfo[i].MaxMhz / 1000.f);
    }
}

bool CPdhCpuFreq::GetCpuFreq(float& freq)
{
    if (max_cpu_freq <= 0)
        QueryMaxCpuFreq();
    if (max_cpu_freq <= 0)
        return false;

    double value{};
    if (QueryValue(value))
    {
        freq = value / 100 * max_cpu_freq;
        return true;
    }
    return false;
}

void CPdhCpuFreq::Release()
{
    CPdhQuery::Release();
    max_cpu_freq = 0;
}

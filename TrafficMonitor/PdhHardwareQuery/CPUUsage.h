#pragma once
#include <Pdh.h>
#include <PdhMsg.h>
#include "PdhQuery.h"

class CPdhCPUUsage : public CPdhQuery
{
public:
    CPdhCPUUsage();

    ~CPdhCPUUsage()
    {
    }

    bool GetCPUUsage(int& cpu_usage);

};

//////////////////////////////////////////////////////////////////////////////////
class CCPUUsage
{
public:
    CCPUUsage();

    ~CCPUUsage()
    {}

    int GetCpuUsage(bool use_cpu_time);

    // 关闭底层的PDH查询并释放句柄；下次通过PDH获取利用率时会按需重建。
    void ReleasePdhQuery();
    // 底层PDH查询是否已创建。
    bool IsPdhQueryInitialized() const;

private:
    int GetCpuUsageByGetSystemTimes();

private:

    FILETIME m_preidleTime{};
    FILETIME m_prekernelTime{};
    FILETIME m_preuserTime{};

    CPdhCPUUsage m_pdh_cup_usage_query;
};

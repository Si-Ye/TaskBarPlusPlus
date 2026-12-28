#include "stdafx.h"
#include "DiskUsage.h"
#include <algorithm>
#include <cmath>

CPdhDiskUsage::CPdhDiskUsage()
    : CPdhQuery(_T("\\PhysicalDisk(*)\\% Idle Time"))
{
    //不在构造时创建PDH查询；首次使用时按需初始化
}

CPdhDiskUsage::~CPdhDiskUsage()
{
}

void CPdhDiskUsage::Release()
{
    CPdhQuery::Release();
    m_isAvailable = false;
    m_namesLoaded = false;
    m_diskNames.clear();
    m_values.clear();
    m_last_query_tick = 0;
}

bool CPdhDiskUsage::EnsureReady()
{
    if (!isInitialized)
    {
        if (!Initialize())
        {
            m_isAvailable = false;
            return false;
        }
    }
    m_isAvailable = true;
    if (!m_namesLoaded)
        m_namesLoaded = ExtractDiskNames();
    return m_isAvailable;
}

bool CPdhDiskUsage::ExtractDiskNames()
{
    m_diskNames.clear();
    if (!RefreshValues())
        return false;

    for (const auto& item : m_values)
    {
        CString name(item.name.c_str());
        m_diskNames.push_back(name);
    }
    return true;
}

bool CPdhDiskUsage::RefreshValues()
{
    const ULONGLONG now = GetTickCount64();
    // Name lookup and value lookup belong to the same acquisition. Reuse its
    // snapshot instead of collecting a second rate sample microseconds later.
    if (m_last_query_tick != 0 && now - m_last_query_tick < 100) return !m_values.empty();
    m_last_query_tick = now;
    m_values.clear();
    return QueryValues(m_values);
}

int CPdhDiskUsage::CalculateUtilization(double idleTime) const
{
    // 关键处理：NVMe/RAID等多队列磁盘的空闲时间可能 >100%
    // 例如: 4队列磁盘空闲时间=400% → 实际空闲=100% → 利用率=0%
    if (idleTime > 100.0)
        idleTime = 100.0;

    // 确保范围在0-100
    idleTime = (std::max)(0.0, (std::min)(100.0, idleTime));

    // 利用率 = 100% - 空闲时间
    double utilization = 100.0 - idleTime;
    return static_cast<int>(utilization + 0.5); // 四舍五入
}

bool CPdhDiskUsage::GetDiskUsage(int diskIndex, int& usage)
{
    usage = 0;
    if (!EnsureReady())
        return false;

    if (!RefreshValues())
        return false;

    if (diskIndex >= 0 && diskIndex < static_cast<int>(m_diskNames.size()))
    {
        const auto& selected = m_diskNames[diskIndex];
        // PDH instance ordering may change after hotplug. Keep the selected
        // disk identity rather than silently displaying a different disk.
        for (const auto& item : m_values)
        {
            if (item.name == selected.GetString())
            {
                usage = CalculateUtilization(item.value);
                return true;
            }
        }
    }
    return false;

}

bool CPdhDiskUsage::IsAvailable()
{
    return EnsureReady();
}

const std::vector<CString>& CPdhDiskUsage::GetDiskNames()
{
    EnsureReady();
    return m_diskNames;
}

int CPdhDiskUsage::FindDiskIndex(const std::wstring diskName)
{
    const auto& names = GetDiskNames();
    for (int i = 0; i < static_cast<int>(names.size()); i++)
    {
        if (diskName == names[i].GetString())
        {
            return i;
        }
    }
    return -1;
}

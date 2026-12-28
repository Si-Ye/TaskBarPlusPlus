#pragma once
#include "PdhQuery.h"

class CPdhDiskUsage : public CPdhQuery
{
public:
    CPdhDiskUsage();
    ~CPdhDiskUsage();

    // 获取指定物理磁盘的利用率（0-100）
    // diskIndex: 0=第一个物理磁盘, 1=第二个...
    // 返回值: true=成功, false=失败（首次调用通常失败，需间隔200ms+重试）
    bool GetDiskUsage(int diskIndex, /*out*/ int& usage);

    // 获取物理磁盘名称列表（首次调用时按需创建查询并枚举）
    const std::vector<CString>& GetDiskNames();

    //根据名称查找一个硬盘的序号（首次调用时按需创建查询并枚举）
    int FindDiskIndex(const std::wstring diskName);

    // 检查磁盘监控是否可用（首次调用时按需创建查询）
    bool IsAvailable();

    // 释放PDH查询和缓存的磁盘列表，下次访问时按需重建
    void Release() override;

private:
    // 首次访问时创建查询并枚举磁盘名称
    bool EnsureReady();
    // 从计数器实例提取磁盘名称
    bool ExtractDiskNames();
    bool RefreshValues();

    // 处理空闲时间
    int CalculateUtilization(double idleTime) const;

private:
    bool m_isAvailable{ false };
    bool m_namesLoaded{ false };
    std::vector<CString> m_diskNames;  // 磁盘名称列表，按PDH返回顺序
    std::vector<CounterValueItem> m_values;
    ULONGLONG m_last_query_tick{};
};

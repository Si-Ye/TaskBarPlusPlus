#pragma once
#include <windows.h>
#include <tchar.h>
#include <string>
#include <vector>
#include <Pdh.h>
#include <PdhMsg.h>

class CPdhQuery
{
public:
    CPdhQuery(LPCTSTR _fullCounterPath);
    virtual ~CPdhQuery();

    // 关闭PDH查询并释放句柄。可重复调用；下次读取时会按需重新创建。
    virtual void Release();
    bool IsInitialized() const { return isInitialized; }

    // Reads never sleep or retry. A newly opened rate counter is warming up;
    // the caller schedules its next sample and treats false as unavailable.

protected:
    // 首次读取时按需创建查询
    bool Initialize();
    bool EnsureInitialized();
    bool QueryValue(double& value);
    struct CounterValueItem
    {
        std::wstring name;
        double value{};
    };
    bool QueryValues(std::vector<CounterValueItem>& values);

protected:
    HQUERY query = nullptr;
    HCOUNTER counter = nullptr;
    bool isInitialized = false;
    std::basic_string<TCHAR> fullCounterPath;
};

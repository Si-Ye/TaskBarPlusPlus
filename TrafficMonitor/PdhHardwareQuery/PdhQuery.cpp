#include "PdhQuery.h"
#include <cmath>
#include <vector>

CPdhQuery::CPdhQuery(LPCTSTR path) : fullCounterPath(path) {}
CPdhQuery::~CPdhQuery() { Release(); }

void CPdhQuery::Release()
{
    if (query != nullptr) PdhCloseQuery(query);
    query = nullptr;
    counter = nullptr;
    isInitialized = false;
}

bool CPdhQuery::Initialize()
{
    if (isInitialized) return true;
    CPdhQuery::Release();
    if (PdhOpenQuery(nullptr, 0, &query) != ERROR_SUCCESS)
    {
        query = nullptr;
        return false;
    }
    PDH_STATUS status = PdhAddEnglishCounter(query, fullCounterPath.c_str(), 0, &counter);
    if (status != ERROR_SUCCESS)
        status = PdhAddCounter(query, fullCounterPath.c_str(), 0, &counter);
    if (status != ERROR_SUCCESS)
    {
        Release();
        return false;
    }
    // Prime rate counters once. Their first value is allowed to be unavailable.
    PdhCollectQueryData(query);
    isInitialized = true;
    return true;
}

bool CPdhQuery::EnsureInitialized() { return isInitialized || Initialize(); }

namespace {
bool ValidValue(const PDH_FMT_COUNTERVALUE& value)
{
    return (value.CStatus == PDH_CSTATUS_VALID_DATA || value.CStatus == PDH_CSTATUS_NEW_DATA) &&
        std::isfinite(value.doubleValue);
}
}

bool CPdhQuery::QueryValue(double& value)
{
    if (!EnsureInitialized() || PdhCollectQueryData(query) != ERROR_SUCCESS) return false;
    PDH_FMT_COUNTERVALUE formatted{};
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &formatted) != ERROR_SUCCESS ||
        !ValidValue(formatted)) return false;
    value = formatted.doubleValue;
    return true;
}

bool CPdhQuery::QueryValues(std::vector<CounterValueItem>& values)
{
    values.clear();
    if (!EnsureInitialized() || PdhCollectQueryData(query) != ERROR_SUCCESS) return false;
    DWORD bytes = 0;
    DWORD count = 0;
    PDH_STATUS status = PdhGetFormattedCounterArray(counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
    if (status != PDH_MORE_DATA || bytes == 0) return false;
    // Bound allocation even if a faulty provider reports an unreasonable size.
    if (bytes > 32 * 1024 * 1024) return false;
    std::vector<unsigned char> buffer(bytes);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM*>(buffer.data());
    status = PdhGetFormattedCounterArray(counter, PDH_FMT_DOUBLE, &bytes, &count, items);
    if (status != ERROR_SUCCESS || bytes > buffer.size() || count > buffer.size() / sizeof(*items))
        return false;
    for (DWORD i = 0; i < count; ++i)
    {
        if (items[i].szName == nullptr || !ValidValue(items[i].FmtValue)) continue;
        values.push_back(CounterValueItem{items[i].szName, items[i].FmtValue.doubleValue});
    }
    return !values.empty();
}

#pragma once
#include <windows.h>
using HQUERY = void*;
using HCOUNTER = void*;
using PDH_STATUS = LONG;
constexpr PDH_STATUS PDH_CSTATUS_VALID_DATA = 0;
constexpr PDH_STATUS PDH_CSTATUS_NEW_DATA = 1;
constexpr PDH_STATUS PDH_CSTATUS_INVALID_DATA = 2;
constexpr PDH_STATUS PDH_INVALID_DATA = 3;
constexpr PDH_STATUS PDH_CALC_NEGATIVE_DENOMINATOR = 4;
constexpr PDH_STATUS PDH_CALC_NEGATIVE_VALUE = 5;
constexpr PDH_STATUS PDH_NO_DATA = 6;
constexpr PDH_STATUS PDH_MORE_DATA = 7;
constexpr DWORD PDH_FMT_DOUBLE = 0x200;
struct PDH_FMT_COUNTERVALUE { DWORD CStatus; double doubleValue; };
struct PDH_FMT_COUNTERVALUE_ITEM { LPWSTR szName; PDH_FMT_COUNTERVALUE FmtValue; };
PDH_STATUS PdhOpenQuery(LPCWSTR, DWORD_PTR, HQUERY*);
PDH_STATUS PdhCloseQuery(HQUERY);
PDH_STATUS PdhAddCounter(HQUERY, LPCWSTR, DWORD_PTR, HCOUNTER*);
PDH_STATUS PdhAddEnglishCounter(HQUERY, LPCWSTR, DWORD_PTR, HCOUNTER*);
PDH_STATUS PdhCollectQueryData(HQUERY);
PDH_STATUS PdhGetFormattedCounterValue(HCOUNTER, DWORD, LPDWORD, PDH_FMT_COUNTERVALUE*);
PDH_STATUS PdhGetFormattedCounterArray(HCOUNTER, DWORD, LPDWORD, LPDWORD, PDH_FMT_COUNTERVALUE_ITEM*);
using PDH_FMT_COUNTERVALUE_ITEM_W = PDH_FMT_COUNTERVALUE_ITEM;
#define PdhOpenQueryW PdhOpenQuery
#define PdhAddCounterW PdhAddCounter
#define PdhAddEnglishCounterW PdhAddEnglishCounter
#define PdhGetFormattedCounterArrayW PdhGetFormattedCounterArray

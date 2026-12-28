#include "stdafx.h"
#include "PdhQuery.h"
#include "DiskUsage.h"
#include "GpuUsage.h"
#include "test_harness.h"
#include <cmath>
#include <limits>

namespace {
int opens{}, closes{}, collects{};
tm_gpu::Route route{};
int probes{};
tm_gpu::Subscription* cancel_during_probe{};
DWORD scalar_status = PDH_CSTATUS_VALID_DATA;
double scalar = 42;
bool fail_collect = false;
struct Item { const wchar_t* name; DWORD status; double value; };
std::vector<Item> array_items = {{L"valid", PDH_CSTATUS_VALID_DATA, 20},
    {L"invalid", PDH_CSTATUS_INVALID_DATA, 80},
    {L"nan", PDH_CSTATUS_VALID_DATA, std::numeric_limits<double>::infinity()}};
class Probe : public CPdhQuery {
public:
    Probe() : CPdhQuery(L"fake") {}
    bool Value(double& value) { return QueryValue(value); }
    size_t Values() { std::vector<CounterValueItem> items; return QueryValues(items) ? items.size() : 0; }
};
void StatusAndNoRetry() {
    Probe query;
    TM_CHECK(!query.IsInitialized());
    double value = -1;
    TM_CHECK(query.Value(value)); TM_CHECK_EQ(value, 42.0);
    scalar_status = PDH_CSTATUS_INVALID_DATA;
    const int before = collects;
    TM_CHECK(!query.Value(value)); TM_CHECK_EQ(collects - before, 1);
    TM_CHECK_EQ(value, 42.0);
    scalar_status = PDH_CSTATUS_NEW_DATA;
    TM_CHECK(query.Value(value));
    scalar = std::numeric_limits<double>::quiet_NaN();
    TM_CHECK(!query.Value(value));
    scalar = 42;
    fail_collect = true;
    TM_CHECK(!query.Value(value));
    fail_collect = false;
}
void InvalidArrayInstancesAreExcluded() {
    Probe query;
    TM_CHECK_EQ(query.Values(), size_t(1));
}
void ReleaseAndReopen() {
    Probe query;
    double value = 0;
    const int start_opens = opens, start_closes = closes;
    TM_CHECK(query.Value(value));
    query.Release(); query.Release();
    TM_CHECK(!query.IsInitialized());
    TM_CHECK_EQ(closes - start_closes, 1);
    TM_CHECK(query.Value(value));
    TM_CHECK_EQ(opens - start_opens, 2);
}
void DiskSnapshotAndIdentity() {
    array_items = {{L"0 C:", PDH_CSTATUS_VALID_DATA, 75}, {L"1 D:", PDH_CSTATUS_VALID_DATA, 10}};
    CPdhDiskUsage disk;
    TM_CHECK_EQ(disk.GetDiskNames().size(), size_t(2));
    const int first = disk.FindDiskIndex(L"0 C:");
    TM_CHECK_EQ(first, 0);
    int usage = -1;
    const int before = collects;
    TM_CHECK(disk.GetDiskUsage(first, usage)); TM_CHECK_EQ(usage, 25);
    TM_CHECK_EQ(collects, before);
    array_items = {{L"1 D:", PDH_CSTATUS_VALID_DATA, 5}, {L"0 C:", PDH_CSTATUS_VALID_DATA, 90}};
    Sleep(120);
    TM_CHECK(disk.GetDiskUsage(first, usage)); TM_CHECK_EQ(usage, 10);
    disk.Release(); TM_CHECK(!disk.IsInitialized());
}
void SafeGpuDemand() {
    using namespace tm_gpu;
    Subscription sub;
    CPdhGPUUsage gpu;
    const int before = opens;
    TM_CHECK_EQ(gpu.Sample(sub), Idle);
    TM_CHECK_EQ(probes, 0);
    sub.Select(Mode::Automatic);
    for (int state : {Battery, Protected}) {
        route = {0, state};
        sub.Select(Mode::Automatic, true);
        TM_CHECK_EQ(gpu.Sample(sub), state);
        TM_CHECK_EQ(opens, before);
    }
    route = {0xA2, Protected};
    sub.Select(Mode::Automatic, true);
    cancel_during_probe = &sub;
    TM_CHECK_EQ(gpu.Sample(sub), Idle);
    TM_CHECK_EQ(opens, before);
    TM_CHECK_EQ(sub.Value(), -1);
    sub.Select(Mode::Automatic);
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    TM_CHECK_EQ(opens, before + 1);
    array_items = {{L"pid_7_luid_0x00000000_0x000000a2_phys_0_eng_2_engtype_3D", 0, 17},
                   {L"pid_8_luid_0x00000000_0x000000a2_phys_0_eng_2_engtype_3D", 0, 16},
                   {L"pid_9_luid_0x00000000_0x000000a3_phys_0_eng_2_engtype_3D", 0, 99},
                   {L"pid_4_luid_0x0_0x1000000a2_phys_0_eng_2_engtype_3D", 0, 98}};
    Sleep(220);
    TM_CHECK_EQ(gpu.Sample(sub), 33);
    TM_CHECK_EQ(sub.Value(), 33);
    auto stale = sub.Get();
    sub.Select(Mode::Idle);
    sub.Select(Mode::Automatic);
    TM_CHECK(!sub.Publish(stale, 95));
    TM_CHECK_EQ(sub.Value(), -1);
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    route = {0, Protected};
    const int collected = collects;
    TM_CHECK_EQ(gpu.Sample(sub), Protected);
    TM_CHECK(!gpu.IsInitialized());
    TM_CHECK_EQ(collects, collected);
    route = {0xA3, Protected};
    sub.Select(Mode::Automatic, true);
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    Sleep(220);
    TM_CHECK_EQ(gpu.Sample(sub), 99);
    fail_collect = true;
    for (int i = 0; i < 3; ++i) TM_CHECK_EQ(gpu.Sample(sub), Unavailable);
    TM_CHECK(!gpu.IsInitialized());
    const int closed = opens;
    TM_CHECK_EQ(gpu.Sample(sub), Unavailable);
    TM_CHECK_EQ(opens, closed);
    fail_collect = false;
    Sleep(5100);
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    TM_CHECK_EQ(opens, closed + 1);
    Sleep(220);
    TM_CHECK_EQ(gpu.Sample(sub), 99);
    route = {0xA4, Protected};
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    Sleep(220);
    TM_CHECK_EQ(gpu.Sample(sub), Unavailable);
    TM_CHECK_EQ(sub.Value(), -1);
    sub.Select(Mode::All);
    const int routes = probes;
    TM_CHECK_EQ(gpu.Sample(sub), Warming);
    Sleep(220);
    TM_CHECK_EQ(gpu.Sample(sub), 99);
    TM_CHECK_EQ(probes, routes);
    sub.Select(Mode::Idle);
    TM_CHECK_EQ(gpu.Sample(sub), Idle);
    TM_CHECK(!gpu.IsInitialized());
    TM_CHECK_EQ(sub.Value(), -1);
}
}
tm_gpu::Route tm_gpu::ActiveDisplay() {
    ++probes;
    if (cancel_during_probe) {
        cancel_during_probe->Select(tm_gpu::Mode::Idle);
        cancel_during_probe = nullptr;
    }
    return route;
}
PDH_STATUS PdhOpenQuery(LPCWSTR, DWORD_PTR, HQUERY* query) { ++opens; *query = reinterpret_cast<void*>(1); return 0; }
PDH_STATUS PdhCloseQuery(HQUERY) { ++closes; return 0; }
PDH_STATUS PdhAddCounter(HQUERY, LPCWSTR, DWORD_PTR, HCOUNTER* counter) { *counter = reinterpret_cast<void*>(2); return 0; }
PDH_STATUS PdhAddEnglishCounter(HQUERY q, LPCWSTR p, DWORD_PTR d, HCOUNTER* c) { return PdhAddCounter(q,p,d,c); }
PDH_STATUS PdhCollectQueryData(HQUERY) { ++collects; return fail_collect ? PDH_NO_DATA : 0; }
PDH_STATUS PdhGetFormattedCounterValue(HCOUNTER, DWORD, LPDWORD, PDH_FMT_COUNTERVALUE* value) {
    *value = PDH_FMT_COUNTERVALUE{scalar_status, scalar}; return 0;
}
PDH_STATUS PdhGetFormattedCounterArray(HCOUNTER, DWORD, LPDWORD bytes, LPDWORD count, PDH_FMT_COUNTERVALUE_ITEM* items) {
    *bytes = DWORD(array_items.size() * sizeof(*items)); *count = DWORD(array_items.size());
    if (!items) return PDH_MORE_DATA;
    for (size_t i = 0; i < array_items.size(); ++i)
        items[i] = {const_cast<LPWSTR>(array_items[i].name), {array_items[i].status, array_items[i].value}};
    return 0;
}
int main() {
    tm_test::RunAll({{"StatusAndNoRetry", StatusAndNoRetry},
        {"InvalidArrayInstancesAreExcluded", InvalidArrayInstancesAreExcluded},
        {"ReleaseAndReopen", ReleaseAndReopen}, {"DiskSnapshotAndIdentity", DiskSnapshotAndIdentity},
        {"SafeGpuDemand", SafeGpuDemand}}, "PDH deterministic");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}

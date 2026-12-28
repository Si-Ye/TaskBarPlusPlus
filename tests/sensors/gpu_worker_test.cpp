// Production collector and guarded GPU code, with deterministic PDH and
// display inputs. Neither a physical adapter nor a vendor API is opened.
#include "SensorCollector.h"
#include "GpuPolicy.h"
#include "test_harness.h"
#include <Pdh.h>

namespace {
int opens{}, closes{}, collects{}, probes{};
bool brokenFormat{};
tm_gpu::Route route{0, tm_gpu::Protected};
const wchar_t* instance = L"pid_1_luid_0x00000000_0x00000042_phys_0_eng_1_engtype_3D";

void RebuildOnFormatFailure() {
    tm_sensors::SensorCollector worker;
    auto sample = [&] { return worker.Collect({"gpu.load_percent"}).at(0); };
    auto first = sample();
    TM_CHECK(first.valid);
    TM_CHECK_EQ(first.value, 12.25);
    brokenFormat = true;
    for (int n=0;n<3;++n) TM_CHECK(!sample().valid);
    TM_CHECK_EQ(opens, 1);
    TM_CHECK_EQ(closes, 1);
    const int before = collects;
    TM_CHECK(!sample().valid);
    TM_CHECK_EQ(collects, before);
    Sleep(5100);
    auto after = sample();
    TM_CHECK(after.valid);
    TM_CHECK_EQ(after.value, 12.25);
    TM_CHECK_EQ(opens, 2);
    worker.ReleaseAll();
    TM_CHECK_EQ(opens, closes);
}

void RecoverWithoutPowerEvent() {
    tm_sensors::SensorCollector worker;
    const int before = opens;
    auto sample = [&] { return worker.Collect({"gpu.active_load_percent"}).at(0); };
    route = {0, tm_gpu::Retry};
    auto unknown = sample();
    TM_CHECK(!unknown.valid && unknown.reason=="display_retry");
    TM_CHECK_EQ(opens, before);
    route = {0x42, tm_gpu::Protected};
    TM_CHECK(!sample().valid);
    TM_CHECK_EQ(opens, before);
    Sleep(5100);
    auto restored = sample();
    TM_CHECK(restored.valid);
    TM_CHECK_EQ(opens, before+1);
    route = {0, tm_gpu::Battery};
    const int active = collects;
    auto blocked = sample();
    TM_CHECK(!blocked.valid && blocked.reason == "power_saving");
    TM_CHECK_EQ(collects, active);
    TM_CHECK_EQ(opens, closes);
}
}
tm_gpu::Route tm_gpu::ActiveDisplay() { ++probes; return route; }
PDH_STATUS PdhOpenQuery(LPCWSTR, DWORD_PTR, HQUERY* query) {
    *query = reinterpret_cast<void*>(1); ++opens; brokenFormat=false; return 0;
}
PDH_STATUS PdhCloseQuery(HQUERY) { ++closes; return 0; }
PDH_STATUS PdhAddCounter(HQUERY, LPCWSTR, DWORD_PTR, HCOUNTER* counter) {
    *counter = reinterpret_cast<void*>(2); return 0;
}
PDH_STATUS PdhAddEnglishCounter(HQUERY q, LPCWSTR p, DWORD_PTR d, HCOUNTER* c) { return PdhAddCounter(q,p,d,c); }
PDH_STATUS PdhCollectQueryData(HQUERY) { ++collects; return 0; }
PDH_STATUS PdhGetFormattedCounterValue(HCOUNTER, DWORD, LPDWORD, PDH_FMT_COUNTERVALUE*) { return PDH_NO_DATA; }
PDH_STATUS PdhGetFormattedCounterArray(HCOUNTER, DWORD, LPDWORD bytes, LPDWORD count, PDH_FMT_COUNTERVALUE_ITEM* items) {
    if (brokenFormat) return PDH_NO_DATA;
    *bytes = sizeof(*items); *count = 1;
    if (!items) return PDH_MORE_DATA;
    items[0] = {const_cast<LPWSTR>(instance),{PDH_CSTATUS_VALID_DATA,12.25}};
    return 0;
}
int main() {
    tm_test::RunAll({{"RebuildOnFormatFailure", RebuildOnFormatFailure},
                     {"RecoverWithoutPowerEvent", RecoverWithoutPowerEvent}}, "GPU worker");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}

#include "../../TrafficMonitor/PdhHardwareQuery/GpuAggregation.h"
#include "../../TrafficMonitor/PdhHardwareQuery/GpuPolicy.h"
#include "test_harness.h"
#include <limits>

namespace {
struct Sample { std::wstring name; double value; };
const std::wstring& Name(const Sample& s) { return s.name; }

void SeparatePhysicalEngines() {
    const std::vector<Sample> samples = {
        {L"pid_10_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 30},
        {L"pid_11_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 20},
        {L"pid_12_luid_0x0_0x2_phys_0_eng_0_engtype_3D", 60},
        {L"pid_13_luid_0x0_0x1_phys_0_eng_1_engtype_3D", 70},
        {L"pid_14_luid_0x0_0x1_phys_1_eng_0_engtype_3D", 80},
    };
    double result = -1;
    TM_CHECK(tm_gpu::BusiestEngine(samples, Name, result));
    TM_CHECK_EQ(result, 80.0);
}
void DirectOutputOnly() {
    TM_CHECK_EQ(tm_gpu::PowerBlock(false, 1, 0), tm_gpu::Retry);
    TM_CHECK_EQ(tm_gpu::PowerBlock(true, 255, 0), tm_gpu::Retry);
    TM_CHECK_EQ(tm_gpu::PowerBlock(true, 0, 0), tm_gpu::Battery);
    TM_CHECK_EQ(tm_gpu::PowerBlock(true, 1, 1), tm_gpu::Battery);
    TM_CHECK_EQ(tm_gpu::PowerBlock(true, 1, 0), 0);
    using tm_gpu::DisplayEvidence;
    DisplayEvidence direct{42,42,true,true,true,false,true,true,true};
    TM_CHECK_EQ(direct.Decide().adapter, uint64_t(42));
    for (auto flag : {&DisplayEvidence::active, &DisplayEvidence::connected,
                      &DisplayEvidence::physical, &DisplayEvidence::forced,
                      &DisplayEvidence::singleAdapter, &DisplayEvidence::matches, &DisplayEvidence::powered}) {
        auto uncertain = direct;
        uncertain.*flag = !(direct.*flag);
        TM_CHECK_EQ(uncertain.Decide().adapter, uint64_t(0));
    }
    direct.target = 43;
    TM_CHECK_EQ(direct.Decide().adapter, uint64_t(0));
    direct.source = direct.target = 0;
    TM_CHECK_EQ(direct.Decide().adapter, uint64_t(0));
    TM_CHECK(tm_gpu::MatchesAdapter(L"luid_0x80000001_0xABCDeF01_phys_0_eng_1", 0x80000001abcdef01ull));
    TM_CHECK(!tm_gpu::MatchesAdapter(L"luid_0x0_0x1X_phys_0_eng_1", 1));
    TM_CHECK(!tm_gpu::MatchesAdapter(L"luid_0x0_0x1junk_phys_0_eng_1", 1));
    TM_CHECK(!tm_gpu::MatchesAdapter(L"luid_0x0_0x1", 1));
}
void InvalidAndClamp() {
    double result = -1;
    TM_CHECK(!tm_gpu::BusiestEngine(std::vector<Sample>{{L"3D", 30}}, Name, result));
    const std::vector<Sample> samples = {
        {L"pid_10_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 75},
        {L"pid_11_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 75},
        {L"pid_12_luid_0x0_0x2_phys_0_eng_0_engtype_3D", std::numeric_limits<double>::quiet_NaN()},
    };
    TM_CHECK(tm_gpu::BusiestEngine(samples, Name, result));
    TM_CHECK_EQ(result, 100.0);
}
void WholeMachineMemory() {
    const double mib = 1024 * 1024;
    std::vector<Sample> samples = {
        {L"luid_0x0_0x1_phys_0", 2048 * mib},
        {L"luid_0x0_0x2_phys_0", 4096 * mib},
        {L"_Total", 6144 * mib}
    };
    double bytes = -1;
    TM_CHECK(tm_gpu::DedicatedBytes(samples, Name, bytes));
    TM_CHECK_EQ(bytes / mib, 6144.0);
    samples.push_back(samples.front());
    TM_CHECK(!tm_gpu::DedicatedBytes(samples, Name, bytes));
    TM_CHECK(!tm_gpu::DedicatedBytes(std::vector<Sample>{{L"unknown", mib}}, Name, bytes));
    double total = 0;
    const uint64_t gib = uint64_t(1024) * 1024 * 1024;
    std::vector<tm_gpu::AdapterCapacity> capacities = {{1, true, 8 * gib}, {2, true, 4 * gib}, {3, true, 0}};
    TM_CHECK(tm_gpu::WholeMachineCapacityMiB(capacities, total));
    TM_CHECK_EQ(total, 12288.0);
    capacities.push_back({4, false, 0});
    TM_CHECK(!tm_gpu::WholeMachineCapacityMiB(capacities, total));
    capacities.pop_back(); capacities.push_back(capacities.front());
    TM_CHECK(!tm_gpu::WholeMachineCapacityMiB(capacities, total));
}
}
int main() {
    tm_test::RunAll({{"SeparatePhysicalEngines", SeparatePhysicalEngines},
        {"InvalidAndClamp", InvalidAndClamp}, {"DirectOutputOnly", DirectOutputOnly},
        {"WholeMachineMemory", WholeMachineMemory}}, "gpu aggregation");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}

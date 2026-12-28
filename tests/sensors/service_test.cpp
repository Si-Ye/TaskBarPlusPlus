#include "SensorWorkerClient.h"
#include "test_harness.h"
#include <windows.h>
#include <tlhelp32.h>
#include <chrono>
#include <thread>
#include <string>

using namespace tm_sensors;
namespace {
std::wstring helper;
bool Response(SensorWorkerClient& client, SensorResponse& response, int timeout = 3000) {
    const ULONGLONG deadline = GetTickCount64() + timeout;
    do {
        if (client.Poll(response)) return true;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    return false;
}
DWORD ChildPid() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
    DWORD pid = 0;
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID == GetCurrentProcessId() &&
            _wcsicmp(entry.szExeFile, L"service_fake_helper.exe") == 0) { pid = entry.th32ProcessID; break; }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return pid;
}
size_t Threads(DWORD pid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{}; entry.dwSize = sizeof(entry);
    size_t count = 0;
    if (Thread32First(snapshot, &entry)) do { if (entry.th32OwnerProcessID == pid) ++count; }
        while (Thread32Next(snapshot, &entry));
    CloseHandle(snapshot);
    return count;
}
void PersistentWorkerAndIdle() {
    SensorWorkerClient client;
    std::string error;
    TM_CHECK(client.Start(helper, &error));
    TM_CHECK(client.Request({"memory.total_mb"}, 2000, &error) > 0);
    SensorResponse response;
    TM_CHECK(Response(client, response)); TM_CHECK(response.ok);
    const DWORD pid = ChildPid();
    TM_CHECK(pid != 0);
    const size_t before = Threads(pid);
    for (int i = 0; i < 30; ++i) {
        TM_CHECK(client.Request({"memory.total_mb"}, 2000, &error) > 0);
        TM_CHECK(Response(client, response)); TM_CHECK(response.ok);
    }
    TM_CHECK_EQ(Threads(pid), before);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    FILETIME created{}, exited{}, kernel1{}, user1{}, kernel2{}, user2{};
    TM_CHECK(GetProcessTimes(process, &created, &exited, &kernel1, &user1));
    Sleep(800);
    TM_CHECK(GetProcessTimes(process, &created, &exited, &kernel2, &user2));
    auto ticks = [](FILETIME t) { ULARGE_INTEGER n{}; n.LowPart=t.dwLowDateTime; n.HighPart=t.dwHighDateTime; return n.QuadPart; };
    const auto idle_cpu_ms = (ticks(kernel2) + ticks(user2) - ticks(kernel1) - ticks(user1)) / 10000;
    std::printf("  helper idle CPU milliseconds/800ms: %llu; threads: %zu\n", idle_cpu_ms, before);
    TM_CHECK(idle_cpu_ms < 50);
    client.Stop();
    TM_CHECK(WaitForSingleObject(process, 1000) == WAIT_OBJECT_0);
    CloseHandle(process);
}
void TimeoutExitAndRestart() {
    SensorWorkerClient client;
    client.SetRestartBackoff(20, 50);
    std::string error;
    TM_CHECK(client.Start(helper, &error));
    for (int i = 0; i < 5; ++i) {
        TM_CHECK(client.Request({"cpu.load_percent"}, 100, &error) > 0);
        SensorResponse response;
        TM_CHECK(Response(client, response));
        TM_CHECK(!response.ok); TM_CHECK(response.status == "timeout");
        TM_CHECK(response.error == "collection_timeout");
        Sleep(100);
        client.Poll(response); // reap EOF before the next lazy restart
        TM_CHECK(client.Request({"memory.total_mb"}, 2000, &error) > 0);
        TM_CHECK(Response(client, response)); TM_CHECK(response.ok);
    }
    client.Stop();
    TM_CHECK(ChildPid() == 0);
}
void ExplicitOptIn() {
    std::string error;
    for (bool enabled : {false, true}) {
        SensorWorkerClient client;
        client.SetHwinfoSharedMemoryEnabled(enabled);
        TM_CHECK(client.Start(helper, &error));
        TM_CHECK(client.Request({"cpu.temperature_c"}, 1000, &error) > 0);
        SensorResponse response;
        TM_CHECK(Response(client, response)); TM_CHECK_EQ(response.results.size(), size_t(1));
        if (!response.results.empty()) TM_CHECK(response.results[0].valid == enabled);
        client.Stop();
    }
}
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    helper = argv[1];
    tm_test::RunAll({{"PersistentWorkerAndIdle", PersistentWorkerAndIdle},
        {"TimeoutExitAndRestart", TimeoutExitAndRestart}, {"ExplicitOptIn", ExplicitOptIn}}, "helper service");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}

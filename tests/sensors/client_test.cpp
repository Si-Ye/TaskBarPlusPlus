#include "SensorWorkerClient.h"
#include "test_harness.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace tm_sensors;

namespace {

std::wstring g_fake_path;
int g_marker_counter = 0;

void SetEnv(const wchar_t* name, const std::wstring& value) {
    TM_CHECK(_wputenv_s(name, value.c_str()) == 0);
}

std::wstring TempPath(const wchar_t* tag) {
    wchar_t dir[MAX_PATH] = {};
    const DWORD length = GetTempPathW(MAX_PATH, dir);
    std::wstring path(dir, length);
    path += L"tm_sensors_test_";
    path += std::to_wstring(GetCurrentProcessId());
    path += L"_";
    path += tag;
    path += L"_";
    path += std::to_wstring(++g_marker_counter);
    path += L".pid";
    return path;
}

bool ReadMarker(const std::wstring& path, DWORD& pid) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    char buffer[64] = {};
    DWORD read = 0;
    const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr);
    CloseHandle(file);
    if (!ok || read == 0) {
        return false;
    }
    const unsigned long value = std::strtoul(buffer, nullptr, 10);
    if (value == 0) {
        return false;
    }
    pid = static_cast<DWORD>(value);
    return true;
}

bool WaitMarkerPid(const std::wstring& path, DWORD& pid, int timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (ReadMarker(path, pid)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return ReadMarker(path, pid);
}

bool WaitProcessGone(DWORD pid, int timeout_ms) {
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (process == nullptr) {
        return true;
    }
    const DWORD wait = WaitForSingleObject(process, static_cast<DWORD>(timeout_ms));
    CloseHandle(process);
    return wait == WAIT_OBJECT_0;
}

bool WaitResponse(SensorWorkerClient& client, SensorResponse& response, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (client.Poll(response)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return client.Poll(response);
}

const SensorValue* FindValue(const SensorResponse& response, const std::string& metric) {
    for (const SensorValue& value : response.results) {
        if (value.metric == metric) {
            return &value;
        }
    }
    return nullptr;
}

void CleanupFile(const std::wstring& path) {
    DeleteFileW(path.c_str());
}

void TestConfigAndEmptyRequest() {
    TM_CHECK(std::string(SensorWorkerClient::ConfigKey()) == "advanced_sensors_enabled");
    SensorWorkerClient client;
    SensorResponse response;
    TM_CHECK(!client.Poll(response));
    TM_CHECK(client.State() == WorkerState::Stopped);
    std::string error;
    const int64_t id = client.Request({}, 1000, &error);
    TM_CHECK_EQ(id, static_cast<int64_t>(0));
    TM_CHECK(!error.empty());
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
}

void TestStartFailure() {
    SensorWorkerClient client;
    client.SetRestartBackoff(50, 200);
    std::string error;
    const bool started = client.Start(L"Z:\\this\\path\\does\\not\\exist\\sensor_helper.exe", &error);
    TM_CHECK(!started);
    TM_CHECK(!error.empty());
    TM_CHECK(!client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Backoff);
    client.Stop();
    TM_CHECK(client.State() == WorkerState::Stopped);
}

void TestRequestResponse() {
    const std::wstring marker = TempPath(L"basic");
    CleanupFile(marker);
    SetEnv(L"FAKE_WORKER_MODE", L"normal");
    SetEnv(L"FAKE_WORKER_MARKER", marker);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 200);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        std::printf("  start error: %s\n", error.c_str());
        return;
    }
    TM_CHECK(client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Running);
    DWORD pid = 0;
    TM_CHECK(WaitMarkerPid(marker, pid));

    const std::vector<std::string> metrics = {
        "cpu.load_percent", "memory.total_mb", "thermal.acpi_zone_max_c", "unknown.metric",
    };
    const int64_t id = client.Request(metrics, 2000, &error);
    TM_CHECK(id > 0);
    if (id == 0) {
        std::printf("  request error: %s\n", error.c_str());
        client.Stop();
        CleanupFile(marker);
        return;
    }
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(1));

    SensorResponse response;
    const bool got = WaitResponse(client, response, 3000);
    TM_CHECK(got);
    if (got) {
        TM_CHECK_EQ(response.id, id);
        TM_CHECK(response.status == "ok");
        TM_CHECK(response.ok);
        TM_CHECK(response.error.empty());
        TM_CHECK(response.timestamp_ms > 0);
        TM_CHECK_EQ(response.results.size(), metrics.size());
        if (response.results.size() == metrics.size()) {
            for (size_t i = 0; i < metrics.size(); ++i) {
                TM_CHECK(response.results[i].metric == metrics[i]);
            }
            const SensorValue* cpu = FindValue(response, "cpu.load_percent");
            TM_CHECK(cpu != nullptr && cpu->valid && cpu->value == 12.5);
            TM_CHECK(cpu != nullptr && cpu->unit == "percent" && cpu->provider == "pdh" &&
                     cpu->status == "ok");
            const SensorValue* memory = FindValue(response, "memory.total_mb");
            TM_CHECK(memory != nullptr && memory->valid && memory->value == 32768.0);
            TM_CHECK(memory != nullptr && memory->unit == "MB" && memory->timestamp_ms > 0);
            const SensorValue* thermal = FindValue(response, "thermal.acpi_zone_max_c");
            TM_CHECK(thermal != nullptr && !thermal->valid && thermal->status == "unavailable");
            TM_CHECK(thermal != nullptr && thermal->provider == "acpi_thermal");
            TM_CHECK(thermal != nullptr && thermal->reason == "acpi_zone_unavailable");
            const SensorValue* unknown = FindValue(response, "unknown.metric");
            TM_CHECK(unknown != nullptr && !unknown->valid && unknown->status == "unknown_metric");
        }
    }
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
    client.Stop();
    TM_CHECK(!client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Stopped);
    TM_CHECK(WaitProcessGone(pid, 2000));
    CleanupFile(marker);
}

void TestPipelinedRequests() {
    const std::wstring marker = TempPath(L"pipe");
    CleanupFile(marker);
    SetEnv(L"FAKE_WORKER_MODE", L"normal");
    SetEnv(L"FAKE_WORKER_MARKER", marker);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 200);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        std::printf("  start error: %s\n", error.c_str());
        return;
    }
    DWORD pid = 0;
    TM_CHECK(WaitMarkerPid(marker, pid));

    const int64_t id_a = client.Request({"memory.total_mb", "memory.used_mb"}, 2000);
    const int64_t id_b = client.Request({"cpu.load_percent"}, 2000);
    const int64_t id_c = client.Request({"thermal.acpi_zone_max_c"}, 2000);
    TM_CHECK(id_a > 0);
    TM_CHECK_EQ(id_b, id_a + 1);
    TM_CHECK_EQ(id_c, id_a + 2);
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(3));

    std::map<int64_t, SensorResponse> responses;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (responses.size() < 3 && std::chrono::steady_clock::now() < deadline) {
        SensorResponse response;
        if (client.Poll(response)) {
            TM_CHECK(responses.find(response.id) == responses.end());
            responses.emplace(response.id, std::move(response));
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    TM_CHECK_EQ(responses.size(), static_cast<size_t>(3));
    if (responses.size() == 3) {
        const SensorResponse& a = responses[id_a];
        TM_CHECK(a.status == "ok" && a.ok);
        TM_CHECK_EQ(a.results.size(), static_cast<size_t>(2));
        if (a.results.size() == 2) {
            TM_CHECK(a.results[0].metric == "memory.total_mb" && a.results[0].value == 32768.0);
            TM_CHECK(a.results[1].metric == "memory.used_mb" && a.results[1].value == 16384.0);
        }
        const SensorResponse& b = responses[id_b];
        TM_CHECK(b.status == "ok" && b.results.size() == 1);
        if (!b.results.empty()) {
            TM_CHECK(b.results[0].metric == "cpu.load_percent" && b.results[0].value == 12.5);
        }
        const SensorResponse& c = responses[id_c];
        TM_CHECK(c.status == "ok" && c.results.size() == 1);
        if (!c.results.empty()) {
            TM_CHECK(c.results[0].status == "unavailable" && !c.results[0].valid);
        }
    }
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
    client.Stop();
    TM_CHECK(WaitProcessGone(pid, 2000));
    CleanupFile(marker);
}

void TestStopStartAndStoppedRequest() {
    const std::wstring marker1 = TempPath(L"stop1");
    CleanupFile(marker1);
    SetEnv(L"FAKE_WORKER_MODE", L"normal");
    SetEnv(L"FAKE_WORKER_MARKER", marker1);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 200);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        return;
    }
    DWORD pid1 = 0;
    TM_CHECK(WaitMarkerPid(marker1, pid1));
    const int64_t id = client.Request({"memory.total_mb"}, 2000, &error);
    TM_CHECK(id > 0);
    SensorResponse response;
    TM_CHECK(WaitResponse(client, response, 3000));
    TM_CHECK(response.ok);
    client.Stop();
    TM_CHECK(!client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Stopped);
    TM_CHECK(WaitProcessGone(pid1, 2000));

    // A stopped client must not silently respawn the helper.
    error.clear();
    TM_CHECK_EQ(client.Request({"memory.total_mb"}, 2000, &error), static_cast<int64_t>(0));
    TM_CHECK(!error.empty());
    TM_CHECK(!client.IsRunning());
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));

    const std::wstring marker2 = TempPath(L"stop2");
    CleanupFile(marker2);
    SetEnv(L"FAKE_WORKER_MARKER", marker2);
    const bool restarted = client.Start(g_fake_path, &error);
    TM_CHECK(restarted);
    if (restarted) {
        DWORD pid2 = 0;
        TM_CHECK(WaitMarkerPid(marker2, pid2));
        TM_CHECK(pid2 != pid1);
        const int64_t id2 = client.Request({"cpu.load_percent"}, 2000, &error);
        TM_CHECK(id2 > 0);
        SensorResponse second;
        TM_CHECK(WaitResponse(client, second, 3000));
        TM_CHECK(second.ok);
        if (!second.results.empty()) {
            TM_CHECK(second.results[0].value == 12.5);
        }
        client.Stop();
        TM_CHECK(WaitProcessGone(pid2, 2000));
    }
    CleanupFile(marker1);
    CleanupFile(marker2);
}

void TestTimeoutKillAndRecovery() {
    const std::wstring marker = TempPath(L"timeout");
    CleanupFile(marker);
    SetEnv(L"FAKE_WORKER_MODE", L"hang");
    SetEnv(L"FAKE_WORKER_MARKER", marker);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 300);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        std::printf("  start error: %s\n", error.c_str());
        return;
    }
    DWORD pid1 = 0;
    TM_CHECK(WaitMarkerPid(marker, pid1));

    const auto begin = std::chrono::steady_clock::now();
    const int64_t id = client.Request({"memory.total_mb"}, 300, &error);
    TM_CHECK(id > 0);
    if (id == 0) {
        std::printf("  request error: %s\n", error.c_str());
        client.Stop();
        CleanupFile(marker);
        return;
    }
    SensorResponse timeout;
    const bool got = WaitResponse(client, timeout, 6000);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - begin)
                                .count();
    TM_CHECK(got);
    TM_CHECK(elapsed_ms >= 500);
    if (got) {
        TM_CHECK_EQ(timeout.id, id);
        TM_CHECK(timeout.status == "timeout");
        TM_CHECK(!timeout.ok);
        TM_CHECK(timeout.error == "client_timeout");
        TM_CHECK(!timeout.reason.empty());
        TM_CHECK_EQ(timeout.results.size(), static_cast<size_t>(1));
        if (!timeout.results.empty()) {
            TM_CHECK(timeout.results[0].metric == "memory.total_mb");
            TM_CHECK(!timeout.results[0].valid);
            TM_CHECK(timeout.results[0].status == "timeout");
        }
    }
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
    TM_CHECK(!client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Backoff);
    TM_CHECK(WaitProcessGone(pid1, 3000));

    SetEnv(L"FAKE_WORKER_MODE", L"normal");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    error.clear();
    const int64_t id2 = client.Request({"memory.total_mb"}, 3000, &error);
    TM_CHECK(id2 > 0);
    if (id2 == 0) {
        std::printf("  recovery request error: %s\n", error.c_str());
    } else {
        SensorResponse recovered;
        TM_CHECK(WaitResponse(client, recovered, 4000));
        TM_CHECK(recovered.ok);
        const SensorValue* memory = FindValue(recovered, "memory.total_mb");
        TM_CHECK(memory != nullptr && memory->valid && memory->value == 32768.0);
    }
    TM_CHECK(client.IsRunning());
    DWORD pid2 = 0;
    TM_CHECK(WaitMarkerPid(marker, pid2));
    TM_CHECK(pid2 != pid1);
    client.Stop();
    TM_CHECK(WaitProcessGone(pid2, 2000));
    CleanupFile(marker);
}

void TestCrashRecovery() {
    const std::wstring marker = TempPath(L"crash");
    const std::wstring crash_file = marker + L".crash";
    CleanupFile(marker);
    CleanupFile(crash_file);
    SetEnv(L"FAKE_WORKER_MODE", L"crash_once");
    SetEnv(L"FAKE_WORKER_MARKER", marker);
    SetEnv(L"FAKE_WORKER_CRASH_FILE", crash_file);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 300);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        std::printf("  start error: %s\n", error.c_str());
        return;
    }
    DWORD pid1 = 0;
    TM_CHECK(WaitMarkerPid(marker, pid1));
    const int64_t id = client.Request({"memory.total_mb"}, 1000, &error);
    TM_CHECK(id > 0);
    SensorResponse failed;
    const bool got = WaitResponse(client, failed, 4000);
    TM_CHECK(got);
    if (got) {
        TM_CHECK_EQ(failed.id, id);
        TM_CHECK(failed.status == "error");
        TM_CHECK(!failed.ok);
        TM_CHECK(failed.error == "worker_exited");
        TM_CHECK_EQ(failed.results.size(), static_cast<size_t>(1));
        if (!failed.results.empty()) {
            TM_CHECK(failed.results[0].metric == "memory.total_mb");
            TM_CHECK(!failed.results[0].valid);
            TM_CHECK(failed.results[0].status == "unavailable");
        }
    }
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
    TM_CHECK(!client.IsRunning());
    TM_CHECK(client.State() == WorkerState::Backoff);
    TM_CHECK(WaitProcessGone(pid1, 2000));

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    error.clear();
    const int64_t id2 = client.Request({"memory.total_mb"}, 3000, &error);
    TM_CHECK(id2 > 0);
    if (id2 == 0) {
        std::printf("  recovery request error: %s\n", error.c_str());
    }
    DWORD pid2 = 0;
    SensorResponse recovered;
    TM_CHECK(WaitResponse(client, recovered, 4000));
    TM_CHECK(recovered.ok);
    TM_CHECK(WaitMarkerPid(marker, pid2));
    TM_CHECK(pid2 != pid1);
    client.Stop();
    TM_CHECK(WaitProcessGone(pid2, 2000));
    CleanupFile(marker);
    CleanupFile(crash_file);
}

void TestGarbageLineIgnored() {
    const std::wstring marker = TempPath(L"garbage");
    CleanupFile(marker);
    SetEnv(L"FAKE_WORKER_MODE", L"garbage");
    SetEnv(L"FAKE_WORKER_MARKER", marker);

    SensorWorkerClient client;
    client.SetRestartBackoff(50, 200);
    std::string error;
    const bool started = client.Start(g_fake_path, &error);
    TM_CHECK(started);
    if (!started) {
        return;
    }
    DWORD pid = 0;
    TM_CHECK(WaitMarkerPid(marker, pid));
    const int64_t id = client.Request({"memory.total_mb"}, 2000, &error);
    TM_CHECK(id > 0);
    SensorResponse response;
    const bool got = WaitResponse(client, response, 3000);
    TM_CHECK(got);
    if (got) {
        TM_CHECK_EQ(response.id, id);
        TM_CHECK(response.ok);
        TM_CHECK_EQ(response.results.size(), static_cast<size_t>(1));
    }
    TM_CHECK(client.LastError().find("invalid response from sensor helper") != std::string::npos);
    TM_CHECK(client.IsRunning());
    TM_CHECK_EQ(client.PendingCount(), static_cast<size_t>(0));
    client.Stop();
    TM_CHECK(WaitProcessGone(pid, 2000));
    CleanupFile(marker);
}

void TestTimeoutPollLatencyAndImmediateStop() {
    const std::wstring marker = TempPath(L"timeout_stop");
    CleanupFile(marker);
    SetEnv(L"FAKE_WORKER_MODE", L"hang");
    SetEnv(L"FAKE_WORKER_MARKER", marker);
    SensorWorkerClient client;
    std::string error;
    TM_CHECK(client.Start(g_fake_path, &error));
    DWORD pid = 0;
    TM_CHECK(WaitMarkerPid(marker, pid));
    TM_CHECK(client.Request({"memory.total_mb"}, 100, &error) > 0);
    SensorResponse response;
    bool got = false;
    long long longest_poll_ms = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < deadline && !got) {
        const auto begin = std::chrono::steady_clock::now();
        got = client.Poll(response);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - begin).count();
        longest_poll_ms = (std::max)(longest_poll_ms, elapsed);
        if (!got) Sleep(10);
    }
    TM_CHECK(got);
    TM_CHECK(response.error == "client_timeout");
    std::printf("  longest timeout Poll: %lld ms\n", longest_poll_ms);
    TM_CHECK(longest_poll_ms < 200); // old synchronous cleanup waits at least 500 ms
    client.Stop(); // may overlap the reaper; must join it without holding the mutex
    TM_CHECK(WaitProcessGone(pid, 1000));
    TM_CHECK(client.State() == WorkerState::Stopped);
    CleanupFile(marker);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: client_test <fake_sensor_worker.exe>\n");
        return 2;
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, nullptr, 0);
    g_fake_path.resize(static_cast<size_t>(length > 0 ? length - 1 : 0));
    if (length > 1) {
        MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, &g_fake_path[0], length);
    }
    const DWORD attributes = GetFileAttributesW(g_fake_path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        std::printf("fake helper not found: %s\n", argv[1]);
        return 2;
    }

    const std::vector<tm_test::TestCase> tests = {
        {"ConfigAndEmptyRequest", TestConfigAndEmptyRequest},
        {"StartFailure", TestStartFailure},
        {"RequestResponse", TestRequestResponse},
        {"PipelinedRequests", TestPipelinedRequests},
        {"StopStartAndStoppedRequest", TestStopStartAndStoppedRequest},
        {"TimeoutKillAndRecovery", TestTimeoutKillAndRecovery},
        {"CrashRecovery", TestCrashRecovery},
        {"GarbageLineIgnored", TestGarbageLineIgnored},
        {"TimeoutPollLatencyAndImmediateStop", TestTimeoutPollLatencyAndImmediateStop},
    };
    tm_test::RunAll(tests, "client");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}

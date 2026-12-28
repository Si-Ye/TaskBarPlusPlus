// Scriptable stand-in for TrafficMonitorSensors.exe used by the client tests.
// It speaks the same newline-delimited JSON protocol, but its failure modes
// are selected with environment variables so a single binary can play the
// healthy, hanging, crashing and malformed-output workers.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "SensorJson.h"

using namespace tm_sensors;

namespace {

std::string GetEnvA(const char* name) {
    char buffer[1024] = {};
    const DWORD length = GetEnvironmentVariableA(name, buffer, static_cast<DWORD>(sizeof(buffer)));
    if (length == 0 || length >= sizeof(buffer)) {
        return std::string();
    }
    return std::string(buffer, length);
}

std::wstring GetEnvW(const wchar_t* name) {
    wchar_t buffer[1024] = {};
    const DWORD length = GetEnvironmentVariableW(name, buffer, 1024);
    if (length == 0 || length >= 1024) {
        return std::wstring();
    }
    return std::wstring(buffer, length);
}

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool FileExists(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void WriteTextFile(const std::wstring& path, const std::string& text) {
    if (path.empty()) {
        return;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(file);
}

JsonValue MakeResult(const std::string& metric) {
    struct KnownMetric {
        const char* name;
        double value;
        const char* unit;
        const char* provider;
    };
    static const KnownMetric kKnown[] = {
        {"cpu.load_percent", 12.5, "percent", "pdh"},
        {"cpu.frequency_mhz", 2750.0, "MHz", "powrprof"},
        {"gpu.load_percent", 7.5, "percent", "pdh"},
        {"gpu.vram_used_mb", 4096.0, "MB", "registry"},
        {"gpu.vram_total_mb", 8192.0, "MB", "registry"},
        {"memory.used_percent", 50.0, "percent", "globalmemorystatus"},
        {"memory.used_mb", 16384.0, "MB", "globalmemorystatus"},
        {"memory.total_mb", 32768.0, "MB", "globalmemorystatus"},
        {"memory.committed_mb", 20000.0, "MB", "getperformanceinfo"},
        {"disk.usage_percent", 3.0, "percent", "pdh"},
        {"disk.read_bytes_per_sec", 1024.0, "B/s", "pdh"},
        {"disk.write_bytes_per_sec", 2048.0, "B/s", "pdh"},
    };

    JsonValue item = JsonValue::MakeObject();
    item.Set("metric", JsonValue::MakeString(metric));
    item.Set("timestamp", JsonValue::MakeInt(NowMs()));

    if (metric == "gpu.active_load_percent") {
        const auto scenario = GetEnvA("FAKE_WORKER_MODE");
        static bool failedOnce = false;
        const bool temporary = scenario == "transient" && !failedOnce;
        failedOnce = true;
        const bool blocked = temporary || scenario == "battery" || scenario == "unknown_display";
        item.Set("valid", JsonValue::MakeBool(!blocked));
        item.Set("value", JsonValue::MakeNumber(blocked ? 0.0 : 23.0));
        item.Set("unit", JsonValue::MakeString("%"));
        item.Set("provider", JsonValue::MakeString("pdh-active"));
        item.Set("status", JsonValue::MakeString(blocked ? "unavailable" : "ok"));
        item.Set("reason", JsonValue::MakeString(temporary ? "display_retry" : scenario == "battery" ? "power_saving" :
                 (blocked ? "display_unconfirmed" : "")));
        return item;
    }
    if (metric == "thermal.acpi_zone_max_c") {
        item.Set("valid", JsonValue::MakeBool(false));
        item.Set("value", JsonValue::MakeNumber(0.0));
        item.Set("unit", JsonValue::MakeString("C"));
        item.Set("provider", JsonValue::MakeString("acpi_thermal"));
        item.Set("status", JsonValue::MakeString("unavailable"));
        item.Set("reason", JsonValue::MakeString("acpi_zone_unavailable"));
        return item;
    }
    for (const auto& known : kKnown) {
        if (metric == known.name) {
            item.Set("valid", JsonValue::MakeBool(true));
            item.Set("value", JsonValue::MakeNumber(known.value));
            item.Set("unit", JsonValue::MakeString(known.unit));
            item.Set("provider", JsonValue::MakeString(known.provider));
            item.Set("status", JsonValue::MakeString("ok"));
            item.Set("reason", JsonValue::MakeString(""));
            return item;
        }
    }
    item.Set("valid", JsonValue::MakeBool(false));
    item.Set("value", JsonValue::MakeNumber(0.0));
    item.Set("unit", JsonValue::MakeString(""));
    item.Set("provider", JsonValue::MakeString("none"));
    item.Set("status", JsonValue::MakeString("unknown_metric"));
    item.Set("reason", JsonValue::MakeString("unknown metric"));
    return item;
}

int64_t ReadId(const JsonValue& root) {
    const JsonValue* id = root.Find("id");
    if (!id || id->type != JsonValue::Type::Number) {
        return 0;
    }
    return id->is_integer ? id->int_value : static_cast<int64_t>(id->number_value);
}

void WriteJson(const JsonValue& value) {
    std::cout << JsonSerialize(value) << '\n' << std::flush;
}

void WriteErrorLine(int64_t id, const char* error) {
    JsonValue response = JsonValue::MakeObject();
    response.Set("protocol", JsonValue::MakeInt(1));
    response.Set("type", JsonValue::MakeString("response"));
    response.Set("id", JsonValue::MakeInt(id));
    response.Set("status", JsonValue::MakeString("error"));
    response.Set("ok", JsonValue::MakeBool(false));
    response.Set("error", JsonValue::MakeString(error));
    response.Set("timestamp", JsonValue::MakeInt(NowMs()));
    WriteJson(response);
}

}  // namespace

int main() {
    const std::wstring marker = GetEnvW(L"FAKE_WORKER_MARKER");
    if (!marker.empty()) {
        WriteTextFile(marker, std::to_string(GetCurrentProcessId()));
    }
    const std::wstring crash_file = GetEnvW(L"FAKE_WORKER_CRASH_FILE");
    const std::string mode = GetEnvA("FAKE_WORKER_MODE");
    std::cout << std::unitbuf;

    bool first_request = true;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (mode == "crash_once" && first_request) {
            first_request = false;
            if (!FileExists(crash_file)) {
                WriteTextFile(crash_file, "crashed");
                ExitProcess(9);
            }
        }
        if (mode == "hang" && first_request) {
            first_request = false;
            for (;;) {
                Sleep(60000);
            }
        }

        JsonValue root;
        std::string parse_error;
        if (!ParseJson(line, root, parse_error) || root.type != JsonValue::Type::Object) {
            WriteErrorLine(0, "invalid_json");
            continue;
        }
        if (mode == "garbage" && first_request) {
            first_request = false;
            std::cout << "this is not a json response" << '\n' << std::flush;
        } else {
            first_request = false;
        }

        const int64_t id = ReadId(root);
        std::string cmd = "query";
        if (const JsonValue* cmd_value = root.Find("cmd")) {
            if (cmd_value->type == JsonValue::Type::String) {
                cmd = cmd_value->string_value;
            }
        }
        if (cmd == "shutdown") {
            JsonValue response = JsonValue::MakeObject();
            response.Set("protocol", JsonValue::MakeInt(1));
            response.Set("type", JsonValue::MakeString("response"));
            response.Set("id", JsonValue::MakeInt(id));
            response.Set("status", JsonValue::MakeString("ok"));
            response.Set("ok", JsonValue::MakeBool(true));
            response.Set("shutdown", JsonValue::MakeBool(true));
            response.Set("timestamp", JsonValue::MakeInt(NowMs()));
            WriteJson(response);
            return 0;
        }
        if (cmd != "query") {
            WriteErrorLine(id, "invalid_command");
            continue;
        }

        std::vector<std::string> queries;
        if (const JsonValue* queries_value = root.Find("queries")) {
            if (queries_value->type == JsonValue::Type::Array) {
                for (const auto& item : queries_value->array_value) {
                    if (item.type == JsonValue::Type::String) {
                        queries.push_back(item.string_value);
                    }
                }
            }
        }

        JsonValue response = JsonValue::MakeObject();
        response.Set("protocol", JsonValue::MakeInt(1));
        response.Set("type", JsonValue::MakeString("response"));
        response.Set("id", JsonValue::MakeInt(id));
        response.Set("status", JsonValue::MakeString("ok"));
        response.Set("ok", JsonValue::MakeBool(true));
        response.Set("timestamp", JsonValue::MakeInt(NowMs()));
        JsonValue results = JsonValue::MakeArray();
        for (const auto& metric : queries) {
            results.Push(MakeResult(metric));
        }
        response.Set("results", results);
        WriteJson(response);
    }
    return 0;
}

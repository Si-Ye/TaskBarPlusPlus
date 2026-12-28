// TrafficMonitorSensors.exe
//
// Standalone safe-path sensor helper for TrafficMonitor. It exposes PDH/Win32
// metrics over a line-oriented JSON protocol on stdin/stdout. No GUI, no MFC,
// no vendor GPU libraries and no kernel drivers are linked or loaded; metrics
// that cannot be read safely are reported as "unavailable" with a reason.

#include "SensorCollector.h"
#include "SensorJson.h"
#include "SensorMetrics.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <functional>
#include <string>
#include <thread>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using tm_sensors::JsonValue;

constexpr const char* kVersion = "1.0.0";
constexpr int kProtocolVersion = 1;
constexpr size_t kMaxLineBytes = 64 * 1024;
constexpr int kMinTimeoutMs = 100;
constexpr int kMaxTimeoutMs = 30000;

struct Options {
    bool hwinfo_shared_memory = false;
    bool once = false;
    bool list = false;
    bool help = false;
    bool version = false;
    DWORD parent_pid = 0;
    int idle_timeout_ms = 0;
    int request_timeout_ms = 3000;
    std::vector<std::string> allowed_queries;
};

std::string Utf8FromWide(const std::wstring& text) {
    if (text.empty()) {
        return std::string();
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return std::string();
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), needed,
                        nullptr, nullptr);
    return out;
}

std::string Trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                           text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool WriteAll(HANDLE handle, const char* data, size_t size) {
    size_t written_total = 0;
    while (written_total < size) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>((std::min)(size - written_total,
                                                          static_cast<size_t>(0x10000)));
        if (!WriteFile(handle, data + written_total, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        written_total += written;
    }
    return true;
}

bool WriteLine(HANDLE handle, const std::string& line) {
    std::string data = line;
    data.push_back('\n');
    return WriteAll(handle, data.data(), data.size());
}

JsonValue BuildResultJson(const tm_sensors::MetricResult& result) {
    JsonValue obj = JsonValue::MakeObject();
    obj.Set("metric", JsonValue::MakeString(result.metric));
    obj.Set("valid", JsonValue::MakeBool(result.valid));
    obj.Set("value", result.valid ? JsonValue::MakeNumber(result.value) : JsonValue::MakeNull());
    obj.Set("unit", JsonValue::MakeString(result.unit));
    obj.Set("provider", JsonValue::MakeString(result.provider));
    obj.Set("status", JsonValue::MakeString(result.status));
    obj.Set("reason", JsonValue::MakeString(result.reason));
    obj.Set("timestamp", JsonValue::MakeInt(result.timestamp_ms));
    return obj;
}

std::string BuildResponseJson(int64_t id, const std::string& status, bool ok,
                              const std::vector<tm_sensors::MetricResult>& results,
                              const std::string& error = std::string(),
                              const std::string& reason = std::string(), bool shutdown = false,
                              bool once = false, int timeout_ms = 0) {
    JsonValue root = JsonValue::MakeObject();
    root.Set("protocol", JsonValue::MakeInt(kProtocolVersion));
    root.Set("type", JsonValue::MakeString("response"));
    root.Set("id", JsonValue::MakeInt(id));
    root.Set("status", JsonValue::MakeString(status));
    root.Set("ok", JsonValue::MakeBool(ok));
    root.Set("timestamp", JsonValue::MakeInt(tm_sensors::NowEpochMs()));
    if (!error.empty()) {
        root.Set("error", JsonValue::MakeString(error));
    }
    if (!reason.empty()) {
        root.Set("reason", JsonValue::MakeString(reason));
    }
    if (shutdown) {
        root.Set("shutdown", JsonValue::MakeBool(true));
    }
    if (once) {
        root.Set("once", JsonValue::MakeBool(true));
    }
    if (timeout_ms > 0) {
        root.Set("timeout_ms", JsonValue::MakeInt(timeout_ms));
    }
    JsonValue array = JsonValue::MakeArray();
    for (const auto& result : results) {
        array.Push(BuildResultJson(result));
    }
    root.Set("results", array);
    return JsonSerialize(root);
}

std::string BuildCatalogJson() {
    JsonValue root = JsonValue::MakeObject();
    root.Set("protocol", JsonValue::MakeInt(kProtocolVersion));
    root.Set("type", JsonValue::MakeString("catalog"));
    root.Set("version", JsonValue::MakeString(kVersion));
    JsonValue array = JsonValue::MakeArray();
    for (const auto& info : tm_sensors::GetMetricCatalog()) {
        JsonValue obj = JsonValue::MakeObject();
        obj.Set("name", JsonValue::MakeString(info.name));
        obj.Set("unit", JsonValue::MakeString(info.unit));
        obj.Set("provider", JsonValue::MakeString(info.provider));
        obj.Set("description", JsonValue::MakeString(info.description));
        array.Push(obj);
    }
    root.Set("metrics", array);
    return JsonSerialize(root);
}

std::string UsageText() {
    return "TrafficMonitorSensors " + std::string(kVersion) + "\n"
           "Safe-path sensor helper (PDH / Win32 / read-only registry).\n"
           "\n"
           "Usage:\n"
           "  TrafficMonitorSensors.exe --once [--queries a,b] [--request-timeout-ms N]\n"
           "  TrafficMonitorSensors.exe --list\n"
           "  TrafficMonitorSensors.exe [--parent-pid PID] [--idle-timeout-ms N]\n"
           "                             [--request-timeout-ms N] [--queries a,b]\n"
           "                             [--hwinfo-shared-memory] (explicit passive opt-in)\n"
           "  TrafficMonitorSensors.exe --version | --help\n"
           "\n"
           "Serve mode reads one JSON request per line from stdin and writes one JSON\n"
           "response per line to stdout:\n"
           "  {\"id\":1,\"queries\":[\"cpu.load_percent\",\"memory.used_mb\"],\"timeout_ms\":3000}\n"
           "  {\"id\":2,\"cmd\":\"shutdown\"}\n"
           "Exit codes: 0 EOF/shutdown, 2 bad arguments, 3 collection timeout.\n";
}

bool ParseUnsigned(const wchar_t* text, unsigned long long max_value, unsigned long long& out) {
    if (!text || !*text) {
        return false;
    }
    wchar_t* end = nullptr;
    errno = 0;
    const unsigned long long value = std::wcstoull(text, &end, 10);
    if (errno != 0 || end == text || *end != L'\0' || value > max_value) {
        return false;
    }
    out = value;
    return true;
}

bool ParseArguments(int argc, wchar_t** argv, Options& options, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        auto need_value = [&](const wchar_t* name, const wchar_t*& value) -> bool {
            if (i + 1 >= argc) {
                error = "missing value for " + Utf8FromWide(name);
                return false;
            }
            value = argv[++i];
            return true;
        };
        if (arg == L"--once") {
            options.once = true;
        } else if (arg == L"--list") {
            options.list = true;
        } else if (arg == L"--help" || arg == L"-h") {
            options.help = true;
        } else if (arg == L"--version") {
            options.version = true;
        } else if (arg == L"--hwinfo-shared-memory") {
            options.hwinfo_shared_memory = true;
        } else if (arg == L"--parent-pid") {
            const wchar_t* value = nullptr;
            if (!need_value(L"--parent-pid", value)) return false;
            unsigned long long parsed = 0;
            if (!ParseUnsigned(value, 0xFFFFFFFFULL, parsed) || parsed == 0) {
                error = "invalid --parent-pid";
                return false;
            }
            options.parent_pid = static_cast<DWORD>(parsed);
        } else if (arg == L"--idle-timeout-ms") {
            const wchar_t* value = nullptr;
            if (!need_value(L"--idle-timeout-ms", value)) return false;
            unsigned long long parsed = 0;
            if (!ParseUnsigned(value, 86400000ULL, parsed)) {
                error = "invalid --idle-timeout-ms";
                return false;
            }
            options.idle_timeout_ms = static_cast<int>(parsed);
        } else if (arg == L"--request-timeout-ms") {
            const wchar_t* value = nullptr;
            if (!need_value(L"--request-timeout-ms", value)) return false;
            unsigned long long parsed = 0;
            if (!ParseUnsigned(value, static_cast<unsigned long long>(kMaxTimeoutMs), parsed) ||
                parsed < static_cast<unsigned long long>(kMinTimeoutMs)) {
                error = "invalid --request-timeout-ms (range 100..30000)";
                return false;
            }
            options.request_timeout_ms = static_cast<int>(parsed);
        } else if (arg == L"--queries") {
            const wchar_t* value = nullptr;
            if (!need_value(L"--queries", value)) return false;
            const std::string csv = Utf8FromWide(value);
            options.allowed_queries.clear();
            size_t start = 0;
            while (start <= csv.size()) {
                const size_t comma = csv.find(',', start);
                const std::string item =
                    csv.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                const std::string trimmed = Trim(item);
                if (!trimmed.empty()) {
                    options.allowed_queries.push_back(trimmed);
                }
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
            if (options.allowed_queries.empty()) {
                error = "--queries requires at least one metric name";
                return false;
            }
        } else {
            error = "unknown argument: " + Utf8FromWide(arg);
            return false;
        }
    }
    if (options.once && (options.list || options.help || options.version)) {
        error = "--once cannot be combined with --list/--help/--version";
        return false;
    }
    if (options.list && (options.help || options.version)) {
        error = "--list cannot be combined with --help/--version";
        return false;
    }
    return true;
}

bool IsAllowed(const Options& options, const std::string& metric) {
    if (options.allowed_queries.empty()) {
        return true;
    }
    return std::find(options.allowed_queries.begin(), options.allowed_queries.end(), metric) !=
           options.allowed_queries.end();
}

struct QueryPlan {
    std::vector<tm_sensors::MetricResult> denied;
    std::vector<bool> is_denied;
    std::vector<std::string> collect_list;
};

QueryPlan PlanQuery(const Options& options, const std::vector<std::string>& metrics) {
    QueryPlan plan;
    plan.is_denied.reserve(metrics.size());
    for (const auto& metric : metrics) {
        if (IsAllowed(options, metric)) {
            plan.is_denied.push_back(false);
            plan.collect_list.push_back(metric);
        } else {
            plan.is_denied.push_back(true);
            tm_sensors::MetricResult denied;
            denied.metric = metric;
            denied.valid = false;
            denied.provider = "none";
            denied.status = "query_not_allowed";
            denied.reason = "metric is not in the helper's allowed query set";
            denied.timestamp_ms = tm_sensors::NowEpochMs();
            plan.denied.push_back(denied);
        }
    }
    return plan;
}

std::vector<tm_sensors::MetricResult> MergeResults(const QueryPlan& plan,
                                                   std::vector<tm_sensors::MetricResult>& collected) {
    std::vector<tm_sensors::MetricResult> merged;
    merged.reserve(plan.is_denied.size());
    size_t denied_index = 0;
    size_t collected_index = 0;
    for (bool denied : plan.is_denied) {
        if (denied) {
            if (denied_index < plan.denied.size()) {
                merged.push_back(plan.denied[denied_index++]);
            }
        } else if (collected_index < collected.size()) {
            merged.push_back(collected[collected_index++]);
        }
    }
    return merged;
}

std::vector<tm_sensors::MetricResult> CollectWithDenied(
    tm_sensors::SensorCollector& collector, const Options& options,
    const std::vector<std::string>& metrics) {
    QueryPlan plan = PlanQuery(options, metrics);
    std::vector<tm_sensors::MetricResult> collected;
    if (!plan.collect_list.empty()) {
        collected = collector.Collect(plan.collect_list);
    }
    return MergeResults(plan, collected);
}

struct ParsedRequest {
    bool parsed = false;
    int64_t id = 0;
    std::string cmd = "query";
    std::vector<std::string> queries;
    int timeout_ms = 0;
    std::string error;
    std::string reason;
};

int64_t ParseId(const tm_sensors::JsonValue* value) {
    if (!value) {
        return 0;
    }
    if (value->type == tm_sensors::JsonValue::Type::Number) {
        return value->is_integer ? value->int_value : static_cast<int64_t>(value->number_value);
    }
    if (value->type == tm_sensors::JsonValue::Type::String) {
        int64_t parsed = 0;
        const auto res =
            std::from_chars(value->string_value.data(),
                            value->string_value.data() + value->string_value.size(), parsed);
        if (res.ec == std::errc() && res.ptr == value->string_value.data() + value->string_value.size()) {
            return parsed;
        }
    }
    return 0;
}

ParsedRequest ParseRequest(const std::string& line) {
    ParsedRequest request;
    tm_sensors::JsonValue root;
    std::string parse_error;
    if (!tm_sensors::ParseJson(line, root, parse_error)) {
        request.error = "invalid_json";
        request.reason = parse_error;
        return request;
    }
    if (root.type != tm_sensors::JsonValue::Type::Object) {
        request.error = "invalid_request";
        request.reason = "request must be a JSON object";
        return request;
    }
    request.id = ParseId(root.Find("id"));
    if (const auto* cmd = root.Find("cmd")) {
        if (cmd->type == tm_sensors::JsonValue::Type::String) {
            request.cmd = cmd->string_value;
        } else {
            request.error = "invalid_request";
            request.reason = "cmd must be a string";
            return request;
        }
    }
    if (request.cmd == "shutdown") {
        request.parsed = true;
        return request;
    }
    if (request.cmd != "query") {
        request.error = "unsupported_cmd";
        request.reason = "supported commands: query, shutdown";
        return request;
    }
    const tm_sensors::JsonValue* queries = root.Find("queries");
    if (!queries) {
        queries = root.Find("metrics");
    }
    if (!queries || queries->type != tm_sensors::JsonValue::Type::Array) {
        request.error = "invalid_request";
        request.reason = "queries must be an array of metric names";
        return request;
    }
    for (const auto& item : queries->array_value) {
        if (item.type != tm_sensors::JsonValue::Type::String) {
            request.error = "invalid_request";
            request.reason = "queries must contain only strings";
            return request;
        }
        request.queries.push_back(item.string_value);
    }
    if (const auto* timeout = root.Find("timeout_ms")) {
        if (timeout->type == tm_sensors::JsonValue::Type::Number) {
            double raw = timeout->number_value;
            if (raw >= kMinTimeoutMs) {
                if (raw > kMaxTimeoutMs) raw = kMaxTimeoutMs;
                request.timeout_ms = static_cast<int>(raw);
            }
        }
    }
    request.parsed = true;
    return request;
}

// Exactly one collection thread per helper. Jobs and results own their data;
// nothing in the worker references a caller's stack after a timeout. A timed
// out helper exits immediately in the caller, which is its recovery boundary.
class CollectionExecutor {
    struct Job {
        std::vector<std::string> metrics;
        std::vector<tm_sensors::MetricResult> results;
        bool done = false;
    };
    Options options_;
    tm_sensors::SensorCollector collector_;
    std::mutex mutex_;
    std::condition_variable ready_, completed_;
    std::shared_ptr<Job> job_;
    bool stopping_ = false;
    std::thread worker_;
public:
    explicit CollectionExecutor(const Options& options) : options_(options) {
        collector_.SetHwinfoSharedMemoryEnabled(options.hwinfo_shared_memory);
        worker_ = std::thread([this] {
            std::unique_lock<std::mutex> lock(mutex_);
            for (;;) {
                ready_.wait(lock, [this] { return stopping_ || (job_ && !job_->done); });
                if (stopping_) return;
                auto job = job_;
                lock.unlock();
                auto results = CollectWithDenied(collector_, options_, job->metrics);
                lock.lock();
                job->results = std::move(results);
                job->done = true;
                completed_.notify_one();
            }
        });
    }
    ~CollectionExecutor() {
        { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
        ready_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    bool Collect(const std::vector<std::string>& metrics, int timeout_ms,
                 std::vector<tm_sensors::MetricResult>& results) {
        auto job = std::make_shared<Job>();
        job->metrics = metrics;
        std::unique_lock<std::mutex> lock(mutex_);
        job_ = job;
        ready_.notify_one();
        if (!completed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&job] { return job->done; }))
            return false;
        results = std::move(job->results);
        return true;
    }
};

// A blocking pipe reader signals complete chunks/EOF. The serving thread waits
// on this event and the parent process, with one idle-deadline timeout; there is
// no periodic PeekNamedPipe/Sleep wake-up while the helper is idle.
class BlockingInput {
    HANDLE input_;
    HANDLE event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::condition_variable consumed_;
    std::deque<std::string> chunks_;
    size_t queued_bytes_ = 0;
    bool eof_ = false;
    std::thread reader_;
public:
    explicit BlockingInput(HANDLE input) : input_(input) {
        if (!event_) throw std::runtime_error("input event creation failed");
        reader_ = std::thread([this] {
            char buffer[4096];
            while (!stop_.load()) {
                DWORD read = 0;
                const BOOL ok = ReadFile(input_, buffer, sizeof(buffer), &read, nullptr);
                std::unique_lock<std::mutex> lock(mutex_);
                if (!ok || read == 0) { eof_ = true; SetEvent(event_); return; }
                consumed_.wait(lock, [this] { return stop_.load() || queued_bytes_ < 2 * kMaxLineBytes; });
                if (stop_.load()) return;
                chunks_.emplace_back(buffer, read);
                queued_bytes_ += read;
                SetEvent(event_);
            }
        });
    }
    ~BlockingInput() {
        stop_ = true;
        consumed_.notify_one();
        // Cancellation can race the tiny interval immediately before ReadFile.
        // Retry only during shutdown, with kernel waits, and bound cleanup even
        // if an unusual inherited input handle does not support cancellation.
        for (int attempt = 0; attempt < 20; ++attempt) {
            CancelSynchronousIo(reader_.native_handle());
            if (WaitForSingleObject(reader_.native_handle(), 50) == WAIT_OBJECT_0) {
                reader_.join();
                CloseHandle(event_);
                return;
            }
        }
        ExitProcess(0);
    }
    HANDLE Event() const { return event_; }
    bool Take(std::string& text) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& chunk : chunks_) text += chunk;
        chunks_.clear();
        queued_bytes_ = 0;
        consumed_.notify_one();
        if (!eof_) ResetEvent(event_);
        return eof_;
    }
};

int RunOnce(const Options& options, HANDLE out) {
    std::vector<std::string> metrics;
    Options effective = options;
    if (!options.allowed_queries.empty()) {
        metrics = options.allowed_queries;
    } else {
        for (const auto& info : tm_sensors::GetMetricCatalog()) {
            metrics.push_back(info.name);
            // A bare --once is diagnostic, not an opt-in to querying every
            // GPU. Keep the catalog rows and report denied queries honestly.
            const std::string name = info.name;
            if (name != "gpu.load_percent" && name != "gpu.vram_used_mb" && name != "gpu.vram_total_mb")
                effective.allowed_queries.push_back(name);
        }
    }
    CollectionExecutor collector(effective);
    std::vector<tm_sensors::MetricResult> results;
    const bool completed = collector.Collect(metrics, options.request_timeout_ms, results);
    if (!completed) {
        WriteLine(out, BuildResponseJson(1, "timeout", false, {}, "collection_timeout",
                                         "collection exceeded request timeout", false, true,
                                         options.request_timeout_ms));
        ExitProcess(3);
    }
    WriteLine(out, BuildResponseJson(1, "ok", true, results, std::string(), std::string(), false,
                                     true));
    return 0;
}

int RunServe(const Options& options, HANDLE in, HANDLE out) {
    HANDLE parent = nullptr;
    if (options.parent_pid != 0) {
        parent = OpenProcess(SYNCHRONIZE, FALSE, options.parent_pid);
    }
    auto parent_gone = [&]() -> bool {
        return parent != nullptr && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0;
    };

    CollectionExecutor collector(options);
    BlockingInput input(in);
    auto last_activity = std::chrono::steady_clock::now();
    std::string buffer;
    int exit_code = 0;
    bool running = true;
    const auto handle_line = [&](const std::string& line) -> bool {
        ParsedRequest request = ParseRequest(line);
        if (!request.parsed) {
            WriteLine(out, BuildResponseJson(request.id, "error", false, {}, request.error,
                                             request.reason));
            return true;
        }
        if (request.cmd == "shutdown") {
            WriteLine(out, BuildResponseJson(request.id, "ok", true, {}, std::string(),
                                             std::string(), true));
            return false;
        }
        const int timeout_ms =
            request.timeout_ms > 0 ? request.timeout_ms : options.request_timeout_ms;
        std::string response;
        std::vector<tm_sensors::MetricResult> results;
        const bool completed = collector.Collect(request.queries, timeout_ms, results);
        if (!completed) {
            WriteLine(out, BuildResponseJson(request.id, "timeout", false, {}, "collection_timeout",
                                             "collection exceeded request timeout", false, false,
                                             timeout_ms));
            // The collection worker is still blocked inside a Windows API. Exit
            // the process immediately (after flushing the response) so the
            // host can restart it with backoff.
            ExitProcess(3);
        }
        response = BuildResponseJson(request.id, "ok", true, results);
        if (!WriteLine(out, response)) {
            exit_code = 0;
            return false;
        }
        return true;
    };

    while (running) {
        if (parent_gone()) {
            break;
        }
        HANDLE handles[] = {input.Event(), parent};
        DWORD wait_ms = INFINITE;
        if (options.idle_timeout_ms > 0) {
            const auto idle_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - last_activity).count();
            if (idle_ms >= options.idle_timeout_ms) break;
            wait_ms = static_cast<DWORD>(options.idle_timeout_ms - idle_ms);
        }
        const DWORD wait = WaitForMultipleObjects(parent ? 2 : 1, handles, FALSE, wait_ms);
        if (wait != WAIT_OBJECT_0) break;
        const bool eof = input.Take(buffer);
        last_activity = std::chrono::steady_clock::now();

        for (;;) {
            const size_t newline = buffer.find('\n');
            if (newline == std::string::npos) {
                break;
            }
            std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (line.size() > kMaxLineBytes) {
                WriteLine(out, BuildResponseJson(0, "error", false, {}, "line_too_long",
                    "request line exceeds 64 KiB"));
                continue;
            }
            line = Trim(line);
            if (line.empty()) {
                continue;
            }
            if (!handle_line(line)) {
                running = false;
                break;
            }
        }
        if (buffer.size() > kMaxLineBytes) {
            WriteLine(out, BuildResponseJson(0, "error", false, {}, "line_too_long",
                                             "request line exceeds 64 KiB"));
            buffer.clear();
        }
        if (eof) break;
    }

    if (parent) {
        CloseHandle(parent);
    }
    return exit_code;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    Options options;
    std::string arg_error;
    if (!ParseArguments(argc, argv, options, arg_error)) {
        std::fprintf(stderr, "TrafficMonitorSensors: %s\n", arg_error.c_str());
        std::fputs(UsageText().c_str(), stderr);
        return 2;
    }
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (options.help) {
        WriteAll(out, UsageText().data(), UsageText().size());
        return 0;
    }
    if (options.version) {
        const std::string line = "TrafficMonitorSensors " + std::string(kVersion) + "\n";
        WriteAll(out, line.data(), line.size());
        return 0;
    }
    if (options.list) {
        WriteLine(out, BuildCatalogJson());
        return 0;
    }
    if (options.once) {
        return RunOnce(options, out);
    }
    return RunServe(options, in, out);
}

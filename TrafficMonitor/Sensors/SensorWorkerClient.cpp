#include "SensorWorkerClient.h"
#include "SensorJson.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tm_sensors {
namespace {

constexpr int kClientGraceMs = 300;
constexpr size_t kMaxResponseLineBytes = 1024 * 1024;

int64_t SteadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t EpochNowMs() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return static_cast<int64_t>((ui.QuadPart - 116444736000000000ULL) / 10000ULL);
}

int ClampInt(int value, int low, int high) {
    return (std::max)(low, (std::min)(high, value));
}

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

std::wstring QuoteArgument(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted = L"\"";
    for (auto it = argument.begin();; ++it) {
        size_t backslashes = 0;
        while (it != argument.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == argument.end()) {
            quoted.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(*it);
        }
    }
    quoted.push_back(L'"');
    return quoted;
}

std::string ErrorText(const char* what, DWORD code) {
    return std::string(what) + " (error " + std::to_string(static_cast<unsigned long>(code)) + ")";
}

bool WriteAll(HANDLE handle, const char* data, size_t size) {
    size_t written_total = 0;
    while (written_total < size) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(
            (std::min)(size - written_total, static_cast<size_t>(0x10000)));
        if (!WriteFile(handle, data + written_total, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        written_total += written;
    }
    return true;
}

const JsonValue* FindField(const JsonValue& object, const char* name) {
    return object.Find(name);
}

std::string GetStringField(const JsonValue& object, const char* name, const std::string& fallback) {
    const JsonValue* value = FindField(object, name);
    return (value && value->type == JsonValue::Type::String) ? value->string_value : fallback;
}

bool GetBoolField(const JsonValue& object, const char* name, bool fallback) {
    const JsonValue* value = FindField(object, name);
    return (value && value->type == JsonValue::Type::Bool) ? value->bool_value : fallback;
}

int64_t GetIntField(const JsonValue& object, const char* name, int64_t fallback) {
    const JsonValue* value = FindField(object, name);
    if (!value) {
        return fallback;
    }
    if (value->type == JsonValue::Type::Number) {
        return value->is_integer ? value->int_value : static_cast<int64_t>(value->number_value);
    }
    if (value->type == JsonValue::Type::String) {
        int64_t parsed = 0;
        const auto res = std::from_chars(value->string_value.data(),
                                         value->string_value.data() + value->string_value.size(),
                                         parsed);
        if (res.ec == std::errc() &&
            res.ptr == value->string_value.data() + value->string_value.size()) {
            return parsed;
        }
    }
    return fallback;
}

double GetNumberField(const JsonValue& object, const char* name, double fallback) {
    const JsonValue* value = FindField(object, name);
    if (value && value->type == JsonValue::Type::Number) {
        return value->is_integer ? static_cast<double>(value->int_value) : value->number_value;
    }
    return fallback;
}

SensorResponse MakeFailureResponse(int64_t id, const std::vector<std::string>& metrics,
                                   const char* status, const char* error, const char* reason) {
    SensorResponse response;
    response.id = id;
    response.status = status;
    response.ok = false;
    response.error = error;
    response.reason = reason;
    response.timestamp_ms = EpochNowMs();
    for (const auto& metric : metrics) {
        SensorValue value;
        value.metric = metric;
        value.valid = false;
        value.provider = "none";
        value.status = (std::string(status) == "timeout") ? "timeout" : "unavailable";
        value.reason = reason;
        value.timestamp_ms = response.timestamp_ms;
        response.results.push_back(std::move(value));
    }
    return response;
}

}  // namespace

struct SensorWorkerClient::Impl {
    struct RetiredWorker {
        HANDLE process = nullptr;
        HANDLE input = nullptr;
        HANDLE output = nullptr;
        std::thread reader;
        void Reap() {
            if (input) CloseHandle(input);
            if (process) {
                // The deadline already expired: no extra graceful wait here.
                TerminateProcess(process, 1);
                WaitForSingleObject(process, 2000);
            }
            if (reader.joinable()) {
                CancelSynchronousIo(reader.native_handle());
                reader.join();
            }
            if (output) CloseHandle(output);
            if (process) CloseHandle(process);
        }
    };
    struct Pending {
        int64_t deadline_ms = 0;
        int timeout_ms = 0;
        std::vector<std::string> metrics;
    };

    mutable std::mutex mutex_;
    std::wstring exe_path_;
    HANDLE process_ = nullptr;
    HANDLE stdin_write_ = nullptr;
    HANDLE stdout_read_ = nullptr;
    std::thread reader_;
    std::thread reaper_;
    std::atomic<bool> reap_done_{true};
    uint64_t generation_ = 0;
    bool enabled_ = false;
    bool stopping_ = false;
    bool exited_ = false;
    WorkerState state_ = WorkerState::Stopped;
    int64_t next_restart_ms_ = 0;
    int backoff_ms_ = 1000;
    int initial_backoff_ms_ = 1000;
    int max_backoff_ms_ = 30000;
    int idle_timeout_ms_ = 60000;
    int default_timeout_ms_ = 3000;
    bool hwinfo_shared_memory_ = false;
    std::vector<std::string> allowed_queries_;
    int64_t next_id_ = 1;
    std::unordered_map<int64_t, Pending> pending_;
    std::deque<SensorResponse> completed_;
    std::string last_error_;

    void ReaderLoop(HANDLE read_handle, uint64_t generation);
    void HandleResponseLine(const std::string& line, uint64_t generation);
    bool LaunchLocked(std::string* error);
    void CleanupExitedLocked();
    void KillWorkerLocked(std::unique_lock<std::mutex>& lock);
    void RetireTimedOutWorkerLocked(std::unique_lock<std::mutex>& lock);
    bool FinishReaperLocked();
    bool EnsureRunningLocked(std::unique_lock<std::mutex>& lock, std::string* error);

    void ScheduleBackoffLocked() {
        if (!enabled_ || stopping_) {
            return;
        }
        next_restart_ms_ = SteadyNowMs() + backoff_ms_;
        if (backoff_ms_ < max_backoff_ms_) {
            const int64_t doubled = static_cast<int64_t>(backoff_ms_) * 2;
            backoff_ms_ = static_cast<int>((std::min)(doubled, static_cast<int64_t>(max_backoff_ms_)));
        }
    }
};

void SensorWorkerClient::Impl::ReaderLoop(HANDLE read_handle, uint64_t generation) {
    std::string buffer;
    char chunk[4096];
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(read_handle, chunk, sizeof(chunk), &read, nullptr) || read == 0) {
            break;
        }
        buffer.append(chunk, read);
        for (;;) {
            const size_t newline = buffer.find('\n');
            if (newline == std::string::npos) {
                break;
            }
            std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (!line.empty()) {
                HandleResponseLine(line, generation);
            }
        }
        if (buffer.size() > kMaxResponseLineBytes) {
            buffer.clear();
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_) return;
    exited_ = true;
    if (state_ == WorkerState::Running) {
        state_ = WorkerState::Backoff;
    }
    ScheduleBackoffLocked();
}

void SensorWorkerClient::Impl::HandleResponseLine(const std::string& line, uint64_t generation) {
    JsonValue root;
    std::string parse_error;
    if (!ParseJson(line, root, parse_error) || root.type != JsonValue::Type::Object) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation == generation_) last_error_ = "invalid response from sensor helper: " + parse_error;
        return;
    }
    SensorResponse response;
    response.id = GetIntField(root, "id", 0);
    response.status = GetStringField(root, "status", "error");
    response.ok = GetBoolField(root, "ok", false);
    response.error = GetStringField(root, "error", "");
    response.reason = GetStringField(root, "reason", "");
    response.timestamp_ms = GetIntField(root, "timestamp", EpochNowMs());
    const JsonValue* results = root.Find("results");
    if (results && results->type == JsonValue::Type::Array) {
        for (const auto& item : results->array_value) {
            if (item.type != JsonValue::Type::Object) {
                continue;
            }
            SensorValue value;
            value.metric = GetStringField(item, "metric", "");
            value.valid = GetBoolField(item, "valid", false);
            value.value = GetNumberField(item, "value", 0.0);
            value.unit = GetStringField(item, "unit", "");
            value.provider = GetStringField(item, "provider", "none");
            value.status = GetStringField(item, "status", value.valid ? "ok" : "unavailable");
            value.reason = GetStringField(item, "reason", "");
            value.timestamp_ms = GetIntField(item, "timestamp", response.timestamp_ms);
            response.results.push_back(std::move(value));
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_) return;
    const auto it = pending_.find(response.id);
    if (it == pending_.end()) {
        return;  // late response after timeout, or unsolicited output
    }
    pending_.erase(it);
    completed_.push_back(std::move(response));
    // A live helper that answers proves the restart loop is healthy; reset
    // the crash backoff so a later one-off crash retries quickly.
    backoff_ms_ = initial_backoff_ms_;
}

bool SensorWorkerClient::Impl::LaunchLocked(std::string* error) {
    auto fail = [&](const std::string& message) -> bool {
        last_error_ = message;
        if (error) {
            *error = message;
        }
        state_ = enabled_ ? WorkerState::Backoff : WorkerState::Stopped;
        ScheduleBackoffLocked();
        return false;
    };
    if (exe_path_.empty()) {
        return fail("sensor helper path is empty");
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE child_stdin = nullptr;
    HANDLE parent_stdin = nullptr;
    HANDLE parent_stdout = nullptr;
    HANDLE child_stdout = nullptr;
    HANDLE child_stderr = nullptr;
    auto close_handle = [](HANDLE& handle) {
        if (handle) {
            CloseHandle(handle);
            handle = nullptr;
        }
    };
    auto cleanup_handles = [&]() {
        close_handle(child_stdin);
        close_handle(parent_stdin);
        close_handle(parent_stdout);
        close_handle(child_stdout);
        close_handle(child_stderr);
    };

    if (!CreatePipe(&child_stdin, &parent_stdin, &sa, 0)) {
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("CreatePipe(stdin) failed", code));
    }
    if (!SetHandleInformation(parent_stdin, HANDLE_FLAG_INHERIT, 0)) {
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("SetHandleInformation(stdin) failed", code));
    }
    if (!CreatePipe(&parent_stdout, &child_stdout, &sa, 0)) {
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("CreatePipe(stdout) failed", code));
    }
    if (!SetHandleInformation(parent_stdout, HANDLE_FLAG_INHERIT, 0)) {
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("SetHandleInformation(stdout) failed", code));
    }
    // The helper's stderr goes to NUL so diagnostic text can never corrupt the
    // JSON protocol stream on stdout.
    child_stderr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (child_stderr == INVALID_HANDLE_VALUE) {
        child_stderr = nullptr;
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("CreateFile(NUL) failed", code));
    }

    std::wstring command_line = QuoteArgument(exe_path_);
    command_line += L" --parent-pid " + std::to_wstring(GetCurrentProcessId());
    command_line += L" --idle-timeout-ms " + std::to_wstring(idle_timeout_ms_);
    command_line += L" --request-timeout-ms " + std::to_wstring(default_timeout_ms_);
    if (hwinfo_shared_memory_) command_line += L" --hwinfo-shared-memory";
    if (!allowed_queries_.empty()) {
        std::wstring joined;
        for (size_t i = 0; i < allowed_queries_.size(); ++i) {
            if (i != 0) {
                joined.push_back(L',');
            }
            joined += QuoteArgument(std::wstring(allowed_queries_[i].begin(), allowed_queries_[i].end()));
        }
        command_line += L" --queries " + joined;
    }

    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<unsigned char> attribute_buffer(attribute_size);
    auto* attributes =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_buffer.data());
    if (attribute_size == 0 || !InitializeProcThreadAttributeList(attributes, 1, 0, &attribute_size)) {
        const DWORD code = GetLastError();
        cleanup_handles();
        return fail(ErrorText("InitializeProcThreadAttributeList failed", code));
    }
    HANDLE inherited[] = {child_stdin, child_stdout, child_stderr};
    const BOOL attribute_ok =
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                  sizeof(inherited), nullptr, nullptr);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = child_stdin;
    startup.StartupInfo.hStdOutput = child_stdout;
    startup.StartupInfo.hStdError = child_stderr;
    startup.lpAttributeList = attributes;

    std::vector<wchar_t> mutable_command(command_line.begin(), command_line.end());
    mutable_command.push_back(L'\0');
    PROCESS_INFORMATION process_info{};
    const BOOL created =
        attribute_ok &&
        CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, TRUE,
                       // The worker exclusively uses the three inherited pipe
                       // handles. No console or headless conhost is required.
                       DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                       &startup.StartupInfo, &process_info);
    const DWORD create_error = created ? 0 : GetLastError();
    DeleteProcThreadAttributeList(attributes);
    // The child owns its ends now; close only the child-side handles in this
    // process so EOF/shutdown semantics work. The parent ends stay open and
    // become stdin_write_/stdout_read_ below.
    close_handle(child_stdin);
    close_handle(child_stdout);
    close_handle(child_stderr);
    if (!created) {
        close_handle(parent_stdin);
        close_handle(parent_stdout);
        return fail(attribute_ok
                        ? ErrorText("CreateProcessW failed", create_error)
                        : ErrorText("UpdateProcThreadAttribute failed", create_error));
    }
    CloseHandle(process_info.hThread);
    process_ = process_info.hProcess;
    stdin_write_ = parent_stdin;
    stdout_read_ = parent_stdout;
    parent_stdin = nullptr;
    parent_stdout = nullptr;
    exited_ = false;
    state_ = WorkerState::Running;
    next_restart_ms_ = 0;
    try {
        reader_ = std::thread(&Impl::ReaderLoop, this, stdout_read_, ++generation_);
    } catch (...) {
        TerminateProcess(process_, 1);
        WaitForSingleObject(process_, 2000);
        close_handle(process_);
        close_handle(stdin_write_);
        close_handle(stdout_read_);
        return fail("failed to start sensor helper reader thread");
    }
    last_error_.clear();
    return true;
}

void SensorWorkerClient::Impl::CleanupExitedLocked() {
    if (!exited_) {
        return;
    }
    if (reader_.joinable()) {
        reader_.join();
    }
    if (process_) {
        CloseHandle(process_);
        process_ = nullptr;
    }
    if (stdin_write_) {
        CloseHandle(stdin_write_);
        stdin_write_ = nullptr;
    }
    if (stdout_read_) {
        CloseHandle(stdout_read_);
        stdout_read_ = nullptr;
    }
    exited_ = false;
}

void SensorWorkerClient::Impl::KillWorkerLocked(std::unique_lock<std::mutex>& lock) {
    HANDLE process = process_;
    // This process only reads telemetry and owns no user documents. A pending
    // query might be wedged. Limit the grace period on UI-driven cancellation.
    const DWORD grace = pending_.empty() ? 500 : 80;
    HANDLE stdin_write = stdin_write_;
    HANDLE stdout_read = stdout_read_;
    std::thread reader = std::move(reader_);
    std::thread reaper = std::move(reaper_);
    process_ = nullptr;
    stdin_write_ = nullptr;
    stdout_read_ = nullptr;
    lock.unlock();
    if (stdin_write) {
        CloseHandle(stdin_write);
    }
    if (process) {
        if (WaitForSingleObject(process, grace) != WAIT_OBJECT_0) {
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 2000);
        }
        CloseHandle(process);
    }
    if (reader.joinable()) {
        CancelSynchronousIo(reader.native_handle());
        reader.join();
    }
    if (stdout_read) {
        CloseHandle(stdout_read);
    }
    if (reaper.joinable()) reaper.join();
    lock.lock();
    exited_ = false;
}

bool SensorWorkerClient::Impl::FinishReaperLocked() {
    if (!reaper_.joinable()) return true;
    if (!reap_done_.load()) return false;
    reaper_.join(); // already finished; never waits for hardware or pipe I/O
    return true;
}

void SensorWorkerClient::Impl::RetireTimedOutWorkerLocked(std::unique_lock<std::mutex>& lock) {
    auto retired = std::make_shared<RetiredWorker>();
    retired->process = process_;
    retired->input = stdin_write_;
    retired->output = stdout_read_;
    retired->reader = std::move(reader_);
    process_ = nullptr;
    stdin_write_ = nullptr;
    stdout_read_ = nullptr;
    ++generation_; // old EOF/late responses cannot change a restarted worker
    exited_ = false;
    reap_done_ = false;
    try {
        reaper_ = std::thread([this, retired] {
            retired->Reap();
            reap_done_ = true;
        });
    } catch (...) {
        // Resource exhaustion must still reclaim the owned worker. The normal
        // deadline path never waits on the caller/GUI thread.
        lock.unlock();
        retired->Reap();
        lock.lock();
        reap_done_ = true;
    }
}

bool SensorWorkerClient::Impl::EnsureRunningLocked(std::unique_lock<std::mutex>& lock,
                                                   std::string* error) {
    (void)lock;
    if (!FinishReaperLocked()) {
        if (error) *error = "sensor helper cleanup is still in progress";
        return false;
    }
    if (state_ == WorkerState::Running && process_ != nullptr && !exited_) {
        return true;
    }
    CleanupExitedLocked();
    if (!enabled_) {
        const std::string message = "sensor helper is not started";
        last_error_ = message;
        if (error) {
            *error = message;
        }
        return false;
    }
    if (state_ == WorkerState::Running && process_ == nullptr) {
        state_ = WorkerState::Backoff;
    }
    const int64_t now = SteadyNowMs();
    if (state_ == WorkerState::Backoff && now < next_restart_ms_) {
        const std::string message = "sensor helper is in restart backoff";
        last_error_ = message;
        if (error) {
            *error = message;
        }
        return false;
    }
    return LaunchLocked(error);
}

SensorWorkerClient::SensorWorkerClient() : impl_(std::make_unique<Impl>()) {}

SensorWorkerClient::~SensorWorkerClient() {
    Stop();
}

bool SensorWorkerClient::Start(const std::wstring& exe_path, std::string* error) {
    std::unique_lock<std::mutex> lock(impl_->mutex_);
    if (!impl_->FinishReaperLocked()) {
        if (error) *error = "sensor helper cleanup is still in progress";
        return false;
    }
    if (impl_->state_ == WorkerState::Running && impl_->process_ != nullptr && !impl_->exited_) {
        return true;
    }
    impl_->CleanupExitedLocked();
    impl_->exe_path_ = exe_path;
    impl_->enabled_ = true;
    impl_->stopping_ = false;
    impl_->next_restart_ms_ = 0;
    impl_->backoff_ms_ = impl_->initial_backoff_ms_;
    return impl_->LaunchLocked(error);
}

void SensorWorkerClient::Stop() {
    std::unique_lock<std::mutex> lock(impl_->mutex_);
    impl_->enabled_ = false;
    impl_->stopping_ = true;
    if (impl_->stdin_write_) {
        static const char kShutdown[] = "{\"cmd\":\"shutdown\"}\n";
        WriteAll(impl_->stdin_write_, kShutdown, sizeof(kShutdown) - 1);
    }
    impl_->state_ = WorkerState::Stopped;
    impl_->KillWorkerLocked(lock);
    impl_->pending_.clear();
    impl_->completed_.clear();
    impl_->stopping_ = false;
    impl_->next_restart_ms_ = 0;
    impl_->backoff_ms_ = impl_->initial_backoff_ms_;
    impl_->last_error_.clear();
}

bool SensorWorkerClient::IsRunning() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->state_ == WorkerState::Running && impl_->process_ != nullptr && !impl_->exited_;
}

WorkerState SensorWorkerClient::State() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->state_;
}

std::string SensorWorkerClient::LastError() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->last_error_;
}

int64_t SensorWorkerClient::Request(const std::vector<std::string>& metrics, int timeout_ms,
                                    std::string* error) {
    std::unique_lock<std::mutex> lock(impl_->mutex_);
    if (metrics.empty()) {
        const std::string message = "no metrics requested";
        impl_->last_error_ = message;
        if (error) {
            *error = message;
        }
        return 0;
    }
    const int timeout = ClampInt(timeout_ms, 100, 30000);
    std::string local_error;
    if (!impl_->EnsureRunningLocked(lock, &local_error)) {
        if (error) {
            *error = local_error;
        }
        return 0;
    }
    const int64_t id = impl_->next_id_++;
    Impl::Pending pending;
    pending.deadline_ms = SteadyNowMs() + timeout + kClientGraceMs;
    pending.timeout_ms = timeout;
    pending.metrics = metrics;
    impl_->pending_.emplace(id, pending);

    JsonValue root = JsonValue::MakeObject();
    root.Set("id", JsonValue::MakeInt(id));
    JsonValue queries = JsonValue::MakeArray();
    for (const auto& metric : metrics) {
        queries.Push(JsonValue::MakeString(metric));
    }
    root.Set("queries", queries);
    root.Set("timeout_ms", JsonValue::MakeInt(timeout));
    std::string line = JsonSerialize(root);
    line.push_back('\n');
    if (!WriteAll(impl_->stdin_write_, line.data(), line.size())) {
        const DWORD code = GetLastError();
        impl_->pending_.erase(id);
        local_error = ErrorText("failed to write to sensor helper", code);
        impl_->last_error_ = local_error;
        if (error) {
            *error = local_error;
        }
        return 0;
    }
    return id;
}

bool SensorWorkerClient::Poll(SensorResponse& response) {
    std::unique_lock<std::mutex> lock(impl_->mutex_);
    if (!impl_->completed_.empty()) {
        response = std::move(impl_->completed_.front());
        impl_->completed_.pop_front();
        return true;
    }
    if (impl_->exited_) {
        impl_->CleanupExitedLocked();
    }
    if (!impl_->pending_.empty() && impl_->process_ == nullptr) {
        std::vector<int64_t> ids;
        ids.reserve(impl_->pending_.size());
        for (const auto& entry : impl_->pending_) {
            ids.push_back(entry.first);
        }
        std::sort(ids.begin(), ids.end());
        for (int64_t id : ids) {
            auto it = impl_->pending_.find(id);
            if (it == impl_->pending_.end()) {
                continue;
            }
            impl_->completed_.push_back(MakeFailureResponse(
                id, it->second.metrics, "error", "worker_exited",
                "sensor helper exited before responding"));
            impl_->pending_.erase(it);
        }
    }
    if (!impl_->completed_.empty()) {
        response = std::move(impl_->completed_.front());
        impl_->completed_.pop_front();
        return true;
    }
    if (!impl_->pending_.empty() && impl_->process_ != nullptr) {
        const int64_t now = SteadyNowMs();
        bool any_expired = false;
        for (const auto& entry : impl_->pending_) {
            if (entry.second.deadline_ms <= now) {
                any_expired = true;
                break;
            }
        }
        if (any_expired) {
            // Transfer blocking process/pipe cleanup to a supervised reaper.
            // Poll may be called by the UI timer and must return promptly.
            impl_->RetireTimedOutWorkerLocked(lock);
            impl_->state_ =
                impl_->enabled_ ? WorkerState::Backoff : WorkerState::Stopped;
            impl_->ScheduleBackoffLocked();
            std::vector<int64_t> ids;
            ids.reserve(impl_->pending_.size());
            for (const auto& entry : impl_->pending_) {
                ids.push_back(entry.first);
            }
            std::sort(ids.begin(), ids.end());
            for (int64_t id : ids) {
                auto it = impl_->pending_.find(id);
                if (it == impl_->pending_.end()) {
                    continue;
                }
                impl_->completed_.push_back(MakeFailureResponse(
                    id, it->second.metrics, "timeout", "client_timeout",
                    "sensor helper did not respond in time; process terminated"));
                impl_->pending_.erase(it);
            }
            if (!impl_->completed_.empty()) {
                response = std::move(impl_->completed_.front());
                impl_->completed_.pop_front();
                return true;
            }
        }
    }
    return false;
}

size_t SensorWorkerClient::PendingCount() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->pending_.size();
}

void SensorWorkerClient::SetAllowedQueries(const std::vector<std::string>& metrics) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->allowed_queries_ = metrics;
}

void SensorWorkerClient::SetIdleTimeoutMs(int idle_timeout_ms) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->idle_timeout_ms_ = ClampInt(idle_timeout_ms, 0, 86400000);
}

void SensorWorkerClient::SetRestartBackoff(int initial_ms, int max_ms) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->initial_backoff_ms_ = ClampInt(initial_ms, 10, 600000);
    impl_->max_backoff_ms_ = ClampInt(max_ms, impl_->initial_backoff_ms_, 3600000);
    impl_->backoff_ms_ = impl_->initial_backoff_ms_;
}

void SensorWorkerClient::SetDefaultRequestTimeoutMs(int timeout_ms) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->default_timeout_ms_ = ClampInt(timeout_ms, 100, 30000);
}

void SensorWorkerClient::SetHwinfoSharedMemoryEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->hwinfo_shared_memory_ = enabled;
}

}  // namespace tm_sensors

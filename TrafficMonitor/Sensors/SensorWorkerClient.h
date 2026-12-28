#pragma once
// Host-side client for TrafficMonitorSensors.exe.
//
// The client owns one helper process, speaks the line-oriented JSON protocol
// over stdin/stdout, and never waits for a sensor response on the calling
// thread: Request() writes a line and returns an id, Poll() drains completed
// responses. A helper that does not answer within the request timeout is
// terminated and failed requests are reported to the caller.
//
// This header and SensorWorkerClient.cpp use only Win32 + the C++ standard
// library, so they compile into the MFC host and into standalone console
// tests without pulling in MFC/ATL.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tm_sensors {

// Advanced metrics remain opt-in. The host can share the same isolated
// process for visible, protected GPU load with its own exact allowlist.
constexpr const char* kAdvancedSensorsEnabledKey = "advanced_sensors_enabled";

enum class WorkerState {
    Stopped,  // never started, or Stop() was called; Request() will not start it
    Running,  // helper process is alive
    Backoff,  // helper exited/failed; Request() may restart it after the delay
};

struct SensorValue {
    std::string metric;
    bool valid = false;
    double value = 0.0;
    std::string unit;
    std::string provider;
    std::string status;  // ok, stale, unavailable, unknown_query, query_not_allowed, timeout
    std::string reason;
    int64_t timestamp_ms = 0;
};

struct SensorResponse {
    int64_t id = 0;
    std::string status;  // ok, error, timeout
    bool ok = false;
    std::string error;   // protocol / client failure code
    std::string reason;  // human-readable detail
    int64_t timestamp_ms = 0;
    std::vector<SensorValue> results;
};

class SensorWorkerClient {
public:
    SensorWorkerClient();
    ~SensorWorkerClient();
    SensorWorkerClient(const SensorWorkerClient&) = delete;
    SensorWorkerClient& operator=(const SensorWorkerClient&) = delete;

    // Starts the helper (or marks it desired and enters backoff when the
    // executable cannot be launched). Returns true when the process is
    // running. Idempotent while running.
    bool Start(const std::wstring& exe_path, std::string* error = nullptr);

    // Sends a shutdown request (best effort), closes stdin, waits briefly and
    // then terminates the helper. Clears pending requests. No auto-restart
    // happens after Stop() until Start() is called again.
    void Stop();

    bool IsRunning() const;
    WorkerState State() const;
    std::string LastError() const;

    // Sends one query line and returns its request id, or 0 on failure.
    // timeout_ms is clamped to 100..30000; the helper's own timeout is set to
    // the same value and the client kills it slightly later as a backstop.
    // The metrics are validated by the helper; unknown or unsafe-path
    // metrics come back as valid=false without failing the whole request.
    // Callers should normally call Poll() from the same thread that calls
    // Request(). Empty metric lists are rejected.
    int64_t Request(const std::vector<std::string>& metrics, int timeout_ms = 3000,
                    std::string* error = nullptr);

    // Non-blocking. Returns true when a completed response is available.
    // Detects helper exit and request timeouts; timed-out helpers are
    // retired for background termination here; all pending requests complete
    // with an error. Stop/destruction joins any outstanding cleanup.
    bool Poll(SensorResponse& response);

    std::size_t PendingCount() const;

    // Optional helper arguments. Allowed query names are sent to the helper
    // as its --queries allowlist; an empty list allows the whole catalog.
    void SetAllowedQueries(const std::vector<std::string>& metrics);
    // 0 disables the helper idle exit. Default 60000 ms.
    void SetIdleTimeoutMs(int idle_timeout_ms);
    // Crash/restart backoff bounds; defaults 1000 ms and 30000 ms.
    void SetRestartBackoff(int initial_ms, int max_ms);
    // Default timeout used for helpers that cannot receive the per-request
    // timeout (the protocol always sends one; exposed for tests/tuning).
    void SetDefaultRequestTimeoutMs(int timeout_ms);
    // Applies on the next Start/restart; keep disabled unless the user opts in.
    void SetHwinfoSharedMemoryEnabled(bool enabled);

    static const char* ConfigKey() { return kAdvancedSensorsEnabledKey; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace tm_sensors

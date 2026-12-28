#pragma once
#include "../include/PluginInterface.h"
#include <memory>
#include <string>
#include <vector>

namespace tbpp_plugins
{
// Invoke before normal host configuration, single-instance checks, or loading
// plugins. Invalid worker arguments are handled as a failed worker, never by
// falling through into another normal host instance.
bool TryRunWorker(const wchar_t *command_line, int &exit_code);
struct Notice
{
    std::wstring text;
    bool settings_changed{};
};

class Session
{
  public:
    static std::shared_ptr<Session> Start(const std::wstring &executable, const std::wstring &dll,
                                          const std::wstring &config_dir, ITrafficMonitor *host,
                                          unsigned startup_timeout_ms = 2000);
    ~Session();
    ITMPlugin *Plugin() const;
    bool Healthy() const;
    unsigned ErrorCode() const;
    std::wstring ErrorText() const;
    void Stop();
    void Resume();                   // preserves proxy/item addresses; refuses changed item IDs
    bool TakeNotice(Notice &notice); // drain on the host UI thread
    void RefreshHostContext();       // UI thread only: DPI/theme/language getters
    unsigned long WorkerPid() const;

  private:
    Session();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace tbpp_plugins

#ifdef TBPP_PLUGIN_TEST_MFC
#include <afxwin.h>
CWinApp test_app;
#endif
#include "PluginIsolation.h"
#include "PluginIsolationProtocol.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

namespace
{
int failed = 0, checks = 0;
std::atomic_bool delay_formatting{false};
void Check(bool ok, const char *name)
{
    ++checks;
    if (!ok)
    {
        ++failed;
        std::printf("FAIL %s\n", name);
    }
}
bool Until(const std::function<bool()> &check, DWORD timeout = 2500)
{
    const auto deadline = GetTickCount64() + timeout;
    do
    {
        if (check())
            return true;
        Sleep(20);
    } while (GetTickCount64() < deadline);
    return check();
}
class Host final : public ITrafficMonitor
{
  public:
    int GetAPIVersion() override
    {
        return 1;
    }
    const wchar_t *GetVersion() override
    {
        return L"test";
    }
    double GetMonitorValue(MonitorItem i) override
    {
        return i == MI_CPU ? 73 : 0;
    }
    const wchar_t *GetMonitorValueString(MonitorItem, int) override
    {
        if (delay_formatting)
            Sleep(620);
        return L"test";
    }
    void ShowNotifyMessage(const wchar_t *) override
    {
    }
    unsigned short GetLanguageId() const override
    {
        return 1033;
    }
    const wchar_t *GetPluginConfigDir() const override
    {
        return L"";
    }
    int GetDPI(DPIType) const override
    {
        return 120;
    }
    unsigned GetThemeColor() const override
    {
        return RGB(20, 70, 120);
    }
    const wchar_t *GetStringRes(const wchar_t *, const wchar_t *) override
    {
        return L"test";
    }
    void *GetMainWindowHwnd() override
    {
        return nullptr;
    }
    void *GetTaskbarWindowHwnd() override
    {
        return nullptr;
    }
} host;
std::wstring exe, dir, config;
auto Start(const wchar_t *name)
{
    return tbpp_plugins::Session::Start(exe, dir + L"\\" + name, config, &host);
}
bool Gone(DWORD pid)
{
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!p)
        return true;
    bool gone = WaitForSingleObject(p, 2000) == WAIT_OBJECT_0;
    CloseHandle(p);
    return gone;
}
struct Canvas
{
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    uint32_t *pixels{};
    Canvas()
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 80;
        info.bmiHeader.biHeight = -40;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
        old = SelectObject(dc, bitmap);
        SetBkColor(dc, RGB(255, 255, 255));
        SetTextColor(dc, RGB(0, 0, 0));
        Clear();
    }
    void Clear()
    {
        RECT r{0, 0, 80, 40};
        FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
        GdiFlush();
    }
    ~Canvas()
    {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};
void GoodAndLifecycle()
{
    auto session = Start(L"good.dll");
    Check(session->Healthy(), "start good");
    auto *plugin = session->Plugin();
    if (!plugin)
        return;
    Check(std::wstring(plugin->GetInfo(ITMPlugin::TMI_NAME)) == L"Synthetic", "metadata");
    IPluginItem *item = plugin->GetItem(0);
    Check(item && plugin->GetItem(1) && !plugin->GetItem(2), "item enumeration");
    plugin->DataRequired();
    Check(Until([&] { return std::wstring(item->GetItemValueText()).find(L"cpu=73") != std::wstring::npos; }),
          "telemetry snapshot");
    Check(std::wstring(plugin->GetTooltipInfo()).find(L"synthetic") != std::wstring::npos, "tooltip");
    Check(std::wstring(plugin->GetTooltipInfo()).find(L"resource=test") != std::wstring::npos, "resource callback IPC");
    Check(std::wstring(item->GetItemValueText()).find(L"formatted=test") != std::wstring::npos,
          "formatted value callback IPC");
    ITMPlugin::MonitorInfo monitor{};
    monitor.cpu_usage = 41;
    plugin->OnMonitorInfo(monitor);
    Check(Until([&] { return std::wstring(item->GetItemValueText()) == L"monitor:41"; }), "MonitorInfo forwarding");
    plugin->OnExtenedInfo(ITMPlugin::EI_LABEL_TEXT_COLOR, L"extended");
    Check(Until([&] { return std::wstring(item->GetItemValueText()) == L"extended"; }), "configuration forwarding");
    item->OnMouseEvent(IPluginItem::MT_LCLICKED, 1, 2, nullptr, 1);
    Check(Until([&] { return std::wstring(item->GetItemValueText()) == L"mouse"; }), "mouse forwarding");
    item->OnKeboardEvent(65, true, false, false, nullptr, 1);
    Check(Until([&] { return std::wstring(item->GetItemValueText()) == L"keyboard"; }), "keyboard forwarding");
    plugin->OnPluginCommand(0, nullptr, nullptr);
    Check(Until([&] { return plugin->IsCommandChecked(0) != 0; }), "command/check state");
    Check(Until([&] {
              tbpp_plugins::Notice notice;
              return session->TakeNotice(notice) && notice.text == L"synthetic notice";
          }),
          "notification queue");
    plugin->ShowOptionsDialog(nullptr);
    Check(Until([&] { return std::wstring(item->GetItemValueText()) == L"options"; }), "async option callback");
    Check(Until([&] {
              tbpp_plugins::Notice notice;
              return session->TakeNotice(notice) && notice.settings_changed;
          }),
          "option change notice");
    Canvas canvas;
    auto *draw = plugin->GetItem(1);
    LOGFONTW font{};
    font.lfHeight = -30;
    wcscpy_s(font.lfFaceName, L"Segoe UI");
    HFONT custom_font = CreateFontIndirectW(&font);
    HGDIOBJ old_font = SelectObject(canvas.dc, custom_font);
    SIZE extent{};
    GetTextExtentPoint32W(canvas.dc, L"AAAA", 4, &extent);
    Check(Until([&] { return draw->GetItemWidthEx(canvas.dc) == extent.cx; }), "font-specific width IPC");
    SelectObject(canvas.dc, old_font);
    DeleteObject(custom_font);
    Check(Until([&] {
              canvas.Clear();
              draw->DrawItem(canvas.dc, 0, 0, 64, 32, false);
              GdiFlush();
              return (canvas.pixels[0] & 0xffffff) == 0x07d317 && (canvas.pixels[12 * 80 + 12] & 0xffffff) == 0x0d4dc7;
          }),
          "legacy+extended raster");
    // Keep the worker busy while the host queues two distinct paint contexts.
    // A later mode change must not be applied to the preceding draw.
    plugin->OnExtenedInfo(ITMPlugin::EI_VALUE_TEXT_COLOR, L"barrier");
    plugin->OnExtenedInfo(ITMPlugin::EI_DRAW_TASKBAR_WND, L"1");
    canvas.Clear();
    draw->DrawItem(canvas.dc, 0, 0, 64, 32, false);
    GdiFlush();
    Check((canvas.pixels[12 * 80 + 12] & 0xffffff) != 0x0d4dc7, "do not blit cached main frame on taskbar");
    plugin->OnExtenedInfo(ITMPlugin::EI_DRAW_TASKBAR_WND, L"0");
    Check(Until([&] { return std::wstring(draw->GetItemValueText()) == L"taskbar-frame"; }),
          "frame receives preceding taskbar setting");
    canvas.Clear();
    draw->DrawItem(canvas.dc, 0, 0, 64, 32, false);
    Check(Until([&] { return std::wstring(draw->GetItemValueText()) == L"main-frame"; }),
          "later main setting retained");
    plugin->OnExtenedInfo(ITMPlugin::EI_DRAW_TASKBAR_WND, L"1");
    canvas.Clear();
    draw->DrawItem(canvas.dc, 0, 0, 64, 32, false);
    GdiFlush();
    Check((canvas.pixels[12 * 80 + 12] & 0xffffff) == 0xf4873d, "taskbar cache is scoped by drawing surface");
    plugin->OnExtenedInfo(ITMPlugin::EI_DRAW_TASKBAR_WND, L"0");
    canvas.Clear();
    draw->DrawItem(canvas.dc, 0, 0, 64, 32, false);
    GdiFlush();
    Check((canvas.pixels[12 * 80 + 12] & 0xffffff) == 0x0d4dc7, "main cache is scoped by drawing surface");
    const auto pid = session->WorkerPid();
    session->Stop();
    Check(Gone(pid), "stop reaps worker");
    Check(session->WorkerPid() == 0 && !session->Healthy(), "stopped state");
    DWORD baseline = 0;
    GetProcessHandleCount(GetCurrentProcess(), &baseline);
    for (int i = 0; i < 8; ++i)
    {
        session->Resume();
        Check(Until([&] { return session->Healthy(); }), "resume");
        Check(session->Plugin() == plugin && plugin->GetItem(0) == item, "stable proxy pointer");
        const std::wstring desired = L"latest-" + std::to_wstring(i);
        for (int n = 0; n < 85; ++n)
            plugin->OnExtenedInfo(ITMPlugin::EI_LABEL_TEXT_COLOR, (n & 1) ? L"a" : L"b");
        plugin->OnExtenedInfo(ITMPlugin::EI_LABEL_TEXT_COLOR, desired.c_str());
        Check(Until([&] { return std::wstring(item->GetItemValueText()) == desired; }), "latest setting after resume");
        session->Stop();
    }
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    Check(handles <= baseline + 2, "repeat-stop no handle growth");
    std::printf("lifecycle handles: %lu -> %lu\n", baseline, handles);
}
void Faults()
{
    {
        auto slow = Start(L"good.dll");
        const DWORD pid = slow->WorkerPid();
        Check(slow->Healthy(), "start delayed-callback test");
        delay_formatting = true;
        if (slow->Plugin())
            slow->Plugin()->DataRequired();
        Check(Until([&] { return !slow->Healthy(); }) && Gone(pid), "late reply cannot replay command");
        delay_formatting = false;
        slow->Stop();
    }
    for (const auto *name : {L"crash-init.dll", L"hang-init.dll", L"invalid.dll", L"oversize.dll", L"absent.dll"})
    {
        const auto begin = GetTickCount64();
        auto session = Start(name);
        Check(!session->Healthy() && !session->Plugin(), "bad initialization isolated");
        Check(GetTickCount64() - begin < 5000, "bounded bad initialization");
        Check(session->WorkerPid() == 0, "failed init reclaimed");
    }
    auto healthy = Start(L"good.dll");
    for (const auto *name : {L"crash-data.dll", L"hang-data.dll"})
    {
        auto session = Start(name);
        Check(session->Healthy(), "start runtime fault plugin");
        if (!session->Plugin())
            continue;
        const auto begin = GetTickCount64();
        session->Plugin()->DataRequired();
        for (int i = 0; i < 100; ++i)
        {
            session->Plugin()->GetItem(0)->GetItemValueText();
            session->Plugin()->GetTooltipInfo();
        }
        Check(GetTickCount64() - begin < 200, "host getter/dispatch latency bounded");
        Check(Until([&] { return !session->Healthy(); }), "runtime fault contained");
        Check(Until([&] { return session->WorkerPid() == 0; }), "fault worker reclaimed");
        Check(healthy->Healthy(), "other plugin unaffected");
        session->Stop();
    }
    healthy->Stop();
    auto legacy = Start(L"legacy.dll");
    Check(legacy->Healthy() && legacy->Plugin()->GetAPIVersion() == 2, "legacy ABI v2");
    if (legacy->Plugin())
    {
        legacy->Plugin()->DataRequired();
        Check(Until([&] {
                  return std::wstring(legacy->Plugin()->GetItem(0)->GetItemValueText()).find(L"legacy") !=
                         std::wstring::npos;
              }),
              "legacy sampling");
    }
    legacy->Stop();
    auto drawing = Start(L"crash-draw.dll");
    Check(drawing->Healthy(), "draw-fault startup");
    if (drawing->Plugin())
    {
        Canvas canvas;
        drawing->Plugin()->GetItem(1)->DrawItem(canvas.dc, 0, 0, 64, 32, false);
        Check(Until([&] { return !drawing->Healthy(); }), "draw fault isolated");
    }
    drawing->Stop();
}
void ProtocolBoundaries()
{
    tbpp_plugins::ipc::Snapshot data{};
    data.api = 8;
    data.count = 1;
    wcscpy_s(data.items[0].id, L"safe");
    Check(tbpp_plugins::ipc::Valid(data), "valid snapshot");
    data.count = tbpp_plugins::ipc::kItems + 1;
    Check(!tbpp_plugins::ipc::Valid(data), "item cap");
    data.count = 1;
    data.items[0].graph_value = std::numeric_limits<float>::quiet_NaN();
    Check(!tbpp_plugins::ipc::Valid(data), "nonfinite graph rejected");
    data.items[0].graph_value = 0;
    data.items[0].width_ex = 100000;
    Check(!tbpp_plugins::ipc::Valid(data), "width cap");
    data.items[0].width_ex = 0;
    std::fill(std::begin(data.items[0].value), std::end(data.items[0].value), L'X');
    Check(!tbpp_plugins::ipc::Valid(data), "unterminated text rejected");
    int code = 0;
    Check(tbpp_plugins::TryRunWorker(L"test.exe --plugin-worker", code) && code != 0,
          "invalid worker invocation fails closed");
}
void Demo(const std::wstring &dll)
{
    const std::wstring ini = config + L"PluginDemo.dll.ini";
    WritePrivateProfileStringW(L"config", L"show_second", L"1", ini.c_str());
    auto session = tbpp_plugins::Session::Start(exe, dll, config, &host);
    Check(session->Healthy(), "PluginDemo startup");
    auto *plugin = session->Plugin();
    if (!plugin)
    {
        std::printf("Demo error=%u\n", session->ErrorCode());
        return;
    }
    Check(plugin->GetItem(0) && plugin->GetItem(3) && !plugin->GetItem(4), "PluginDemo four items");
    plugin->DataRequired();
    Check(Until([&] {
              return wcslen(plugin->GetItem(0)->GetItemValueText()) > 0 &&
                     wcslen(plugin->GetItem(1)->GetItemValueText()) > 0;
          }),
          "PluginDemo date/time");
    Check(wcslen(plugin->GetItem(1)->GetItemValueText()) == 8, "PluginDemo isolated config read");
    for (int index : {2, 3})
    {
        Canvas canvas;
        auto *item = plugin->GetItem(index);
        Check(item->IsCustomDraw(), "PluginDemo custom item metadata");
        Check(Until([&] {
                  canvas.Clear();
                  item->DrawItem(canvas.dc, 0, 0, 80, 40, false);
                  GdiFlush();
                  if (index == 3)
                  {
                      // Only legacy PNG drawing touches this region: the Ex
                      // icon is at x=2..22 and Ex text starts at x=52 (120 DPI).
                      for (int y = 12; y < 28; ++y)
                          for (int x = 29; x < 45; ++x)
                              if ((canvas.pixels[y * 80 + x] & 0xffffff) != 0xffffff)
                                  return true;
                  }
                  else
                      for (int i = 0; i < 80 * 40; ++i)
                          if ((canvas.pixels[i] & 0xffffff) != 0xffffff)
                              return true;
                  return false;
              }),
              "PluginDemo memory raster");
    }
    const auto pid = session->WorkerPid();
    session->Stop();
    Check(Gone(pid), "PluginDemo shutdown");
    Check(GetPrivateProfileIntW(L"config", L"show_second", 0, ini.c_str()) == 1,
          "PluginDemo config preserved at graceful stop");
}
void OptionFailures()
{
    auto missing = Start(L"no-options.dll");
    Check(missing->Healthy(), "no-options startup");
    if (missing->Plugin())
    {
        missing->Plugin()->ShowOptionsDialog(nullptr);
        Check(Until([&] {
                  tbpp_plugins::Notice note;
                  return missing->TakeNotice(note) && note.text.find(L"未提供") != std::wstring::npos;
              }),
              "missing options notice");
    }
    missing->Stop();
    auto crashing = Start(L"crash-options.dll");
    Check(crashing->Healthy(), "crash-options startup");
    if (crashing->Plugin())
    {
        crashing->Plugin()->ShowOptionsDialog(nullptr);
        Check(Until([&] { return !crashing->Healthy(); }), "options crash isolated");
    }
    crashing->Stop();
    auto hanging = Start(L"hang-options.dll");
    Check(hanging->Healthy(), "hang-options startup");
    if (hanging->Plugin())
    {
        hanging->Plugin()->ShowOptionsDialog(nullptr);
        Sleep(60);
        std::atomic<bool> stopped = false;
        std::thread stopper([&] {
            hanging->Stop();
            stopped = true;
        });
        const auto begin = GetTickCount64();
        for (int i = 0; i < 100; ++i)
            hanging->Plugin()->GetItem(0)->GetItemValueText();
        Check(GetTickCount64() - begin < 200, "UI getters responsive during stop");
        Check(Until([&] { return stopped.load(); }, 3500), "stop hung option is bounded");
        stopper.join();
        Check(hanging->WorkerPid() == 0, "hung option worker reaped");
    }
}
} // namespace
int wmain(int argc, wchar_t **argv)
{
#ifdef TBPP_PLUGIN_TEST_MFC
    if (!AfxWinInit(GetModuleHandleW(nullptr), nullptr, GetCommandLineW(), 0))
        return 3;
#endif
    int code = 0;
    if (tbpp_plugins::TryRunWorker(GetCommandLineW(), code))
        return code;
    if (argc < 3)
        return 2;
    wchar_t filename[32768]{};
    GetModuleFileNameW(nullptr, filename, 32768);
    exe = filename;
    dir = argv[1];
    config = argv[2];
    CreateDirectoryW(config.c_str(), nullptr);
    if (config.back() != L'\\')
        config += L'\\';
    ProtocolBoundaries();
    GoodAndLifecycle();
    Faults();
    OptionFailures();
    if (argc > 3)
        Demo(argv[3]);
    std::printf("plugin isolation: %d checks, %d failures\n", checks, failed);
    return failed ? 1 : 0;
}

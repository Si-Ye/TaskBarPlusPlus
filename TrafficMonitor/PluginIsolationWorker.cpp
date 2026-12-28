#include "PluginIsolation.h"
#include "PluginIsolationProtocol.h"
#include <cmath>
#include <cwchar>
#include <gdiplus.h>
#include <map>
#include <mutex>
#include <objbase.h>
#include <shellapi.h>
#include <string>
#include <vector>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace tbpp_plugins
{
namespace
{
using namespace ipc;
class HostView final : public ITrafficMonitor
{
    Host &host_;
    Shared &shared_;
    HANDLE request_, response_, parent_;
    DWORD owner_thread_ = GetCurrentThreadId();
    std::wstring formatted_;
    std::map<std::pair<std::wstring, std::wstring>, std::wstring> resources_;
    std::mutex notice_mutex_;
    std::wstring notice_;
    uint64_t notice_sequence_{};
    bool Callback(int kind)
    {
        // Plugin-owned background threads cannot race the single command lane.
        if (GetCurrentThreadId() != owner_thread_)
            return false;
        shared_.callback_kind = kind;
        if (InterlockedCompareExchange(&shared_.callback_pending, 1, 0) != 0 || !SetEvent(response_))
        {
            TerminateProcess(GetCurrentProcess(), ERROR_INVALID_DATA);
            return false;
        }
        HANDLE events[] = {parent_, request_};
        const DWORD result = WaitForMultipleObjects(2, events, FALSE, 500);
        if (result != WAIT_OBJECT_0 + 1 || InterlockedCompareExchange(&shared_.callback_pending, 0, 2) != 2)
        {
            // A late callback reply shares the next command's event. Never
            // re-enter the dispatch loop with an ambiguous request pending.
            const DWORD code = result == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_INVALID_DATA;
            shared_.snapshot.error = code;
            TerminateProcess(GetCurrentProcess(), code);
            return false;
        }
        return Terminated(shared_.callback_result);
    }

  public:
    HostView(Shared &shared, HANDLE request, HANDLE response, HANDLE parent)
        : host_(shared.host), shared_(shared), request_(request), response_(response), parent_(parent)
    {
    }
    int GetAPIVersion() override
    {
        return 1;
    }
    const wchar_t *GetVersion() override
    {
        return host_.version;
    }
    double GetMonitorValue(MonitorItem item) override
    {
        const auto index = static_cast<unsigned>(item);
        return index < 13 ? host_.values[index] : 0;
    }
    const wchar_t *GetMonitorValueString(MonitorItem item, int main) override
    {
        thread_local std::wstring background;
        if (GetCurrentThreadId() != owner_thread_)
        {
            background = std::to_wstring(GetMonitorValue(item));
            return background.c_str();
        }
        shared_.callback_item = item;
        shared_.callback_main = main;
        formatted_ = Callback(2) ? shared_.callback_result : std::to_wstring(GetMonitorValue(item));
        return formatted_.c_str();
    }
    void ShowNotifyMessage(const wchar_t *text) override
    {
        std::lock_guard<std::mutex> lock(notice_mutex_);
        notice_ = text ? std::wstring(text, wcsnlen_s(text, 1023)) : std::wstring();
        ++notice_sequence_;
    }
    void PublishNotice(Snapshot &snapshot)
    {
        std::lock_guard<std::mutex> lock(notice_mutex_);
        snapshot.notice_sequence = notice_sequence_;
        Copy(snapshot.notice, notice_.c_str());
    }
    unsigned short GetLanguageId() const override
    {
        return static_cast<unsigned short>(host_.language);
    }
    const wchar_t *GetPluginConfigDir() const override
    {
        return host_.config;
    }
    int GetDPI(DPIType type) const override
    {
        return type == DPI_TASKBAR ? host_.taskbar_dpi : host_.main_dpi;
    }
    unsigned int GetThemeColor() const override
    {
        return host_.color;
    }
    const wchar_t *GetStringRes(const wchar_t *key, const wchar_t *section) override
    {
        if (!key || !section)
            return L"";
        if (wcscmp(key, L"IDS_MEMORY_USAGE") == 0 && wcscmp(section, L"text") == 0)
            return host_.memory_label;
        if (wcscmp(key, L"BCP_47") == 0 && wcscmp(section, L"general") == 0)
            return host_.locale;
        if (GetCurrentThreadId() != owner_thread_)
            return L"";
        const auto identity = std::make_pair(std::wstring(key), std::wstring(section));
        auto found = resources_.find(identity);
        if (found != resources_.end())
            return found->second.c_str();
        Copy(shared_.callback_key, key);
        Copy(shared_.callback_section, section);
        if (!Callback(1))
            return L"";
        return resources_.emplace(identity, shared_.callback_result).first->second.c_str();
    }
    void *GetMainWindowHwnd() override
    {
        return nullptr;
    }
    void *GetTaskbarWindowHwnd() override
    {
        return nullptr;
    }
};

class MemoryDrawer final : public IPluginDrawer
{
    HDC dc_;

  public:
    explicit MemoryDrawer(HDC dc) : dc_(dc)
    {
    }
    int GetAPIVersion() override
    {
        return 1;
    }
    void DrawWindowText(int x, int y, int w, int h, const wchar_t *text, unsigned long color, Alignment align,
                        bool multi, unsigned char) override
    {
        RECT rect{x, y, x + w, y + h};
        SetTextColor(dc_, color);
        SetBkMode(dc_, TRANSPARENT);
        DrawTextW(dc_, text ? text : L"", -1, &rect,
                  (multi ? DT_WORDBREAK : DT_SINGLELINE | DT_VCENTER) | (align == RIGHT    ? DT_RIGHT
                                                                         : align == CENTER ? DT_CENTER
                                                                                           : DT_LEFT));
    }
    void SetDrawRect(int x, int y, int w, int h) override
    {
        HRGN region = CreateRectRgn(x, y, x + w, y + h);
        SelectClipRgn(dc_, region);
        DeleteObject(region);
    }
    void FillRect(int x, int y, int w, int h, unsigned long color, unsigned char) override
    {
        RECT rect{x, y, x + w, y + h};
        HBRUSH brush = CreateSolidBrush(color);
        ::FillRect(dc_, &rect, brush);
        DeleteObject(brush);
    }
    void DrawRectOutLine(int x, int y, int w, int h, unsigned long color, int width, bool dotted, unsigned char,
                         int radius) override
    {
        HPEN pen = CreatePen(dotted ? PS_DOT : PS_SOLID, (std::max)(1, width), color);
        HGDIOBJ old_pen = SelectObject(dc_, pen), old_brush = SelectObject(dc_, GetStockObject(NULL_BRUSH));
        if (radius > 0)
            RoundRect(dc_, x, y, x + w, y + h, radius * 2, radius * 2);
        else
            Rectangle(dc_, x, y, x + w, y + h);
        SelectObject(dc_, old_brush);
        SelectObject(dc_, old_pen);
        DeleteObject(pen);
    }
    void DrawBitmap(void *bitmap, int x, int y, int w, int h, StretchMode mode, unsigned char alpha) override
    {
        BITMAP info{};
        if (!GetObjectW(bitmap, sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight <= 0)
            return;
        HDC source = CreateCompatibleDC(dc_);
        HGDIOBJ old = SelectObject(source, bitmap);
        int sx = 0, sy = 0, sw = info.bmWidth, sh = info.bmHeight;
        if (mode == FIT)
        {
            const double scale = (std::min)(double(w) / sw, double(h) / sh);
            int nw = int(sw * scale), nh = int(sh * scale);
            x += (w - nw) / 2;
            y += (h - nh) / 2;
            w = nw;
            h = nh;
        }
        else if (mode == FILL && w > 0 && h > 0)
        {
            if (double(sw) / sh > double(w) / h)
            {
                int n = int(double(sh) * w / h);
                sx = (sw - n) / 2;
                sw = n;
            }
            else
            {
                int n = int(double(sw) * h / w);
                sy = (sh - n) / 2;
                sh = n;
            }
        }
        if (alpha == 255)
            StretchBlt(dc_, x, y, w, h, source, sx, sy, sw, sh, SRCCOPY);
        else
        {
            BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, 0};
            AlphaBlend(dc_, x, y, w, h, source, sx, sy, sw, sh, blend);
        }
        SelectObject(source, old);
        DeleteDC(source);
    }
    void DrawIcon(void *icon, int x, int y, int w, int h) override
    {
        DrawIconEx(dc_, x, y, (HICON)icon, w, h, 0, nullptr, DI_NORMAL);
    }
    void GetTextExtent(const wchar_t *text, int &w, int &h) override
    {
        SIZE size{};
        GetTextExtentPoint32W(dc_, text ? text : L"", text ? int(wcslen(text)) : 0, &size);
        w = size.cx;
        h = size.cy;
    }
    void DrawLine(int x1, int y1, int x2, int y2, unsigned long color, int width, bool dotted, unsigned char) override
    {
        HPEN pen = CreatePen(dotted ? PS_DOT : PS_SOLID, (std::max)(1, width), color);
        HGDIOBJ old = SelectObject(dc_, pen);
        MoveToEx(dc_, x1, y1, nullptr);
        LineTo(dc_, x2, y2);
        SelectObject(dc_, old);
        DeleteObject(pen);
    }
    void *GetHDC() override
    {
        return dc_;
    }
};

bool Capture(ITMPlugin *plugin, Snapshot &out)
{
    const int version = plugin->GetAPIVersion();
    if (version < 1 || version > 8)
    {
        out.error = ERROR_REVISION_MISMATCH;
        return false;
    }
    out.api = version;
    for (int i = 0; i < ITMPlugin::TMI_MAX; ++i)
        Copy(out.info[i], plugin->GetInfo(ITMPlugin::PluginInfoIndex(i)));
    if (version >= 2)
        Copy(out.tooltip, plugin->GetTooltipInfo());
    out.command_count = 0;
    if (version >= 5)
    {
        const int count = plugin->GetCommandCount();
        if (count < 0 || count > int(kCommands))
        {
            out.error = ERROR_BUFFER_OVERFLOW;
            return false;
        }
        out.command_count = count;
        for (int i = 0; i < count; ++i)
        {
            Copy(out.commands[i], plugin->GetCommandName(i));
            out.checked[i] = plugin->IsCommandChecked(i);
        }
    }
    out.count = 0;
    for (unsigned i = 0; i <= kItems; ++i)
    {
        IPluginItem *item = plugin->GetItem(int(i));
        if (!item)
            break;
        if (i == kItems)
        {
            out.error = ERROR_BUFFER_OVERFLOW;
            return false;
        }
        auto &target = out.items[i];
        Copy(target.name, item->GetItemName());
        const wchar_t *identity = item->GetItemId();
        if (!identity || wcsnlen_s(identity, std::size(target.id)) >= std::size(target.id))
        {
            out.error = ERROR_BUFFER_OVERFLOW;
            return false;
        }
        Copy(target.id, identity);
        Copy(target.label, item->GetItemLableText());
        Copy(target.value, item->GetItemValueText());
        Copy(target.sample, item->GetItemValueSampleText());
        target.custom = item->IsCustomDraw();
        target.width = item->GetItemWidth();
        if (version >= 3 && target.width_ex == 0)
        {
            HDC dc = CreateCompatibleDC(nullptr);
            if (dc)
            {
                target.width_ex = item->GetItemWidthEx(dc);
                DeleteDC(dc);
            }
        }
        if (version >= 6)
        {
            target.graph = item->IsDrawResourceUsageGraph();
            target.graph_value = item->GetResourceUsageGraphValue();
            if (!std::isfinite(target.graph_value))
                target.graph_value = 0;
            target.graph_value = (std::max)(0.0f, (std::min)(1.0f, target.graph_value));
        }
        if (version >= 8)
            target.double_line = item->IsDoubleLineExclusive();
        ++out.count;
    }
    return Valid(out);
}

void Draw(ITMPlugin *plugin, Shared &shared)
{
    const auto &request = shared.request;
    if (request.item >= shared.snapshot.count || request.width <= 0 || request.height <= 0 ||
        request.width > int(kWidth) || request.height > int(kHeight))
        return;
    IPluginItem *item = plugin->GetItem(request.item);
    if (!item)
        return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = request.width;
    info.bmiHeader.biHeight = -request.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap || !bits)
    {
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
        return;
    }
    HGDIOBJ old = SelectObject(dc, bitmap);
    const size_t bytes = size_t(request.width) * request.height * 4;
    memcpy(bits, shared.pixels, bytes);
    HFONT font = CreateFontIndirectW(&request.font);
    HGDIOBJ old_font = font ? SelectObject(dc, font) : nullptr;
    SetBkColor(dc, request.background);
    SetTextColor(dc, request.foreground);
    SetBkMode(dc, TRANSPARENT);
    if (shared.snapshot.api >= 3)
        shared.snapshot.items[request.item].width_ex = item->GetItemWidthEx(dc);
    item->DrawItem(dc, 0, 0, request.width, request.height, request.dark != 0);
    if (shared.snapshot.api >= 8)
    {
        MemoryDrawer drawer(dc);
        item->DrawItemEx(&drawer, 0, 0, request.width, request.height, request.dark != 0);
    }
    GdiFlush();
    memcpy(shared.pixels, bits, bytes);
    shared.pixel_width = request.width;
    shared.pixel_height = request.height;
    if (old_font)
        SelectObject(dc, old_font);
    if (font)
        DeleteObject(font);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

int Worker(HANDLE mapping, HANDLE request_event, HANDLE response_event, HANDLE parent, uint64_t cookie)
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    auto *shared = static_cast<Shared *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (!shared || shared->magic != kMagic || shared->version != kVersion || shared->bytes != sizeof(Shared) ||
        shared->cookie != cookie || GetProcessId(parent) != shared->owner_pid || !Terminated(shared->plugin) ||
        !Terminated(shared->host.config))
        return ERROR_INVALID_DATA;
    Gdiplus::GdiplusStartupInput gdip_input;
    ULONG_PTR gdip{};
    Gdiplus::GdiplusStartup(&gdip, &gdip_input, nullptr);
    const HRESULT com_status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HMODULE module = LoadLibraryExW(shared->plugin, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    ITMPlugin *plugin = nullptr;
    if (!module)
        shared->snapshot.error = GetLastError();
    else
    {
        using Entry = ITMPlugin *(*)();
        auto entry = reinterpret_cast<Entry>(GetProcAddress(module, "TMPluginGetInstance"));
        if (!entry)
            shared->snapshot.error = ERROR_PROC_NOT_FOUND;
        else
            plugin = entry();
        if (!plugin && !shared->snapshot.error)
            shared->snapshot.error = ERROR_INVALID_DATA;
    }
    HostView host(*shared, request_event, response_event, parent);
    if (plugin)
    {
        const int api = plugin->GetAPIVersion();
        if (api < 1 || api > 8)
            shared->snapshot.error = ERROR_REVISION_MISMATCH;
        else
        {
            if (api >= 7)
                plugin->OnInitialize(&host);
            if (api >= 2)
                plugin->OnExtenedInfo(ITMPlugin::EI_CONFIG_DIR, shared->host.config);
            if (!Capture(plugin, shared->snapshot) && !shared->snapshot.error)
                shared->snapshot.error = ERROR_INVALID_DATA;
        }
    }
    host.PublishNotice(shared->snapshot);
    SetEvent(response_event);
    if (!shared->snapshot.error)
        for (;;)
        {
            HANDLE events[] = {parent, request_event};
            if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
                break;
            auto request = shared->request;
            shared->result = 0;
            shared->pixel_width = shared->pixel_height = 0;
            if (request.op == Op::Stop)
            {
                SetEvent(response_event);
                break;
            }
            switch (request.op)
            {
            case Op::Refresh:
                if (request.a)
                    plugin->DataRequired();
                break;
            case Op::Monitor:
                plugin->OnMonitorInfo(request.monitor);
                break;
            case Op::Extended:
                if (shared->snapshot.api >= 2)
                    plugin->OnExtenedInfo(ITMPlugin::ExtendedInfoIndex(request.a), request.text);
                break;
            case Op::Draw:
                Draw(plugin, *shared);
                break;
            case Op::Measure:
                if (shared->snapshot.api >= 3 && request.item < shared->snapshot.count)
                {
                    HDC dc = CreateCompatibleDC(nullptr);
                    HFONT font = CreateFontIndirectW(&request.font);
                    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
                    shared->snapshot.items[request.item].width_ex = plugin->GetItem(request.item)->GetItemWidthEx(dc);
                    if (old)
                        SelectObject(dc, old);
                    if (font)
                        DeleteObject(font);
                    if (dc)
                        DeleteDC(dc);
                }
                break;
            case Op::Mouse:
                if (shared->snapshot.api >= 3 && request.item < shared->snapshot.count)
                    shared->result = plugin->GetItem(request.item)
                                         ->OnMouseEvent(IPluginItem::MouseEventType(request.a), request.b, request.c,
                                                        nullptr, request.flags);
                break;
            case Op::Keyboard:
                if (shared->snapshot.api >= 4 && request.item < shared->snapshot.count)
                    shared->result = plugin->GetItem(request.item)
                                         ->OnKeboardEvent(request.a, (request.b & 1) != 0, (request.b & 2) != 0,
                                                          (request.b & 4) != 0, nullptr, request.flags);
                break;
            case Op::Options:
                shared->result = plugin->ShowOptionsDialog(nullptr);
                break;
            case Op::Command:
                if (shared->snapshot.api >= 5)
                    plugin->OnPluginCommand(request.a, nullptr, nullptr);
                break;
            default:
                break;
            }
            if (!Capture(plugin, shared->snapshot))
            {
                shared->snapshot.error = ERROR_INVALID_DATA;
                SetEvent(response_event);
                break;
            }
            host.PublishNotice(shared->snapshot);
            SetEvent(response_event);
        }
    if (module)
        FreeLibrary(module);
    if (SUCCEEDED(com_status))
        CoUninitialize();
    if (gdip)
        Gdiplus::GdiplusShutdown(gdip);
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    CloseHandle(request_event);
    CloseHandle(response_event);
    CloseHandle(parent);
    return 0;
}
int ProtectedWorker(HANDLE mapping, HANDLE request, HANDLE response, HANDLE parent, uint64_t cookie)
{
    __try
    {
        return Worker(mapping, request, response, parent, cookie);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        TerminateProcess(GetCurrentProcess(), ERROR_UNHANDLED_EXCEPTION);
        return ERROR_UNHANDLED_EXCEPTION;
    }
}
} // namespace
bool TryRunWorker(const wchar_t *command_line, int &exit_code)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(command_line, &argc);
    if (!argv)
        return false;
    bool worker = false;
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--plugin-worker") == 0)
            worker = true;
    if (!worker)
    {
        LocalFree(argv);
        return false;
    }
    exit_code = ERROR_INVALID_PARAMETER;
    if (argc == 7 && wcscmp(argv[1], L"--plugin-worker") == 0)
    {
        uint64_t values[5]{};
        bool valid = true;
        for (int i = 0; i < 5; ++i)
        {
            wchar_t *end = nullptr;
            values[i] = _wcstoui64(argv[i + 2], &end, 10);
            if (!end || *end || values[i] == 0)
                valid = false;
        }
        LocalFree(argv);
        if (valid)
            exit_code = ProtectedWorker(reinterpret_cast<HANDLE>(uintptr_t(values[0])),
                                        reinterpret_cast<HANDLE>(uintptr_t(values[1])),
                                        reinterpret_cast<HANDLE>(uintptr_t(values[2])),
                                        reinterpret_cast<HANDLE>(uintptr_t(values[3])), values[4]);
    }
    else
        LocalFree(argv);
    return true;
}
} // namespace tbpp_plugins
#pragma comment(lib, "msimg32.lib")

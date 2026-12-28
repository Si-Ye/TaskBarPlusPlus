#include "PluginIsolation.h"
#include "PluginIsolationProtocol.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#pragma comment(lib, "gdi32.lib")

namespace tbpp_plugins
{
namespace
{
using namespace ipc;
void Close(HANDLE &handle)
{
    if (handle)
        CloseHandle(handle);
    handle = nullptr;
}
struct DrawStyle
{
    bool taskbar{};
    std::wstring label, value;
    bool operator==(const DrawStyle &) const = default;
};
struct Frame
{
    int width{}, height{}, dark{};
    COLORREF background{}, foreground{};
    DrawStyle style;
    LOGFONTW font{};
    std::vector<uint32_t> pixels;
};
struct Job
{
    Request request{};
    DrawStyle style;
    std::vector<uint32_t> pixels;
};
bool SameFont(const LOGFONTW &a, const LOGFONTW &b)
{
    return memcmp(&a, &b, sizeof(a)) == 0;
}
std::mutex host_text_callbacks;
} // namespace

struct Session::Impl
{
    struct ProxyItem;
    struct ProxyPlugin;
    std::wstring executable, dll, config;
    ITrafficMonitor *source{};
    mutable std::mutex mutex;
    std::condition_variable initialized;
    Snapshot snapshot{};
    Host context{};
    bool have_metadata = false, initialization_done = false;
    std::atomic<bool> healthy{false}, active{false};
    std::atomic<unsigned> error{0};
    std::atomic<DWORD> pid{0};
    HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE queue_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread supervisor;
    std::deque<Job> queue;
    std::map<int, std::wstring> extended;
    std::map<std::pair<unsigned, bool>, Frame> frames;
    DrawStyle CurrentStyleLocked() const
    {
        auto setting = [this](int key) {
            const auto it = extended.find(key);
            return it == extended.end() ? std::wstring{} : it->second;
        };
        return {setting(ITMPlugin::EI_DRAW_TASKBAR_WND) == L"1", setting(ITMPlugin::EI_LABEL_TEXT_COLOR),
                setting(ITMPlugin::EI_VALUE_TEXT_COLOR)};
    }
    std::map<unsigned, LOGFONTW> measured_fonts;
    std::deque<Notice> notices;
    std::wstring last_notice;
    uint64_t notice_sequence{};
    std::unique_ptr<ProxyPlugin> proxy;
    std::vector<std::unique_ptr<ProxyItem>> items;
    void Start();
    void Stop();
    void Loop();
    bool Enqueue(Job job);
    void RefreshTelemetry();
    void RequestDraw(unsigned index, HDC dc, int x, int y, int w, int h, bool dark);
    void Blit(unsigned index, HDC dc, int x, int y, int w, int h, bool dark);
    bool Accept(const Snapshot &value);
    void Notify(std::wstring text, bool changed = false)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (notices.size() >= 16)
            notices.pop_front();
        last_notice = text;
        notices.push_back({std::move(text), changed});
    }
};

struct Session::Impl::ProxyItem final : IPluginItem
{
    Impl *owner;
    unsigned index;
    std::wstring name, id, label, sample;
    ProxyItem(Impl *parent, unsigned i, const Item &item)
        : owner(parent), index(i), name(item.name), id(item.id), label(item.label), sample(item.sample)
    {
    }
    Item Read() const
    {
        std::lock_guard<std::mutex> lock(owner->mutex);
        return owner->snapshot.items[index];
    }
    const wchar_t *GetItemName() const override
    {
        thread_local std::wstring text;
        text = Read().name;
        return text.c_str();
    }
    const wchar_t *GetItemId() const override
    {
        return id.c_str();
    }
    const wchar_t *GetItemLableText() const override
    {
        thread_local std::wstring text;
        text = Read().label;
        return text.c_str();
    }
    const wchar_t *GetItemValueSampleText() const override
    {
        thread_local std::wstring text;
        text = Read().sample;
        return text.c_str();
    }
    const wchar_t *GetItemValueText() const override
    {
        thread_local std::wstring value;
        value = owner->healthy ? Read().value : L"--";
        return value.c_str();
    }
    bool IsCustomDraw() const override
    {
        return Read().custom != 0;
    }
    int GetItemWidth() const override
    {
        return Read().width;
    }
    int GetItemWidthEx(void *dc) const override
    {
        if (dc && owner->active && owner->healthy)
        {
            Job job;
            job.request.op = Op::Measure;
            job.request.item = index;
            GetObjectW(GetCurrentObject((HDC)dc, OBJ_FONT), sizeof(LOGFONTW), &job.request.font);
            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(owner->mutex);
                auto it = owner->measured_fonts.find(index);
                if (it == owner->measured_fonts.end() || !SameFont(it->second, job.request.font))
                {
                    owner->measured_fonts[index] = job.request.font;
                    changed = true;
                }
            }
            if (changed)
                owner->Enqueue(std::move(job));
        }
        return Read().width_ex;
    }
    int IsDrawResourceUsageGraph() const override
    {
        return Read().graph;
    }
    float GetResourceUsageGraphValue() const override
    {
        return owner->healthy ? Read().graph_value : 0;
    }
    int IsDoubleLineExclusive() const override
    {
        return Read().double_line;
    }
    void DrawItem(void *hdc, int x, int y, int w, int h, bool dark) override
    {
        owner->RequestDraw(index, (HDC)hdc, x, y, w, h, dark);
        owner->Blit(index, (HDC)hdc, x, y, w, h, dark);
    }
    // Worker raster includes both ABI draw calls, so the host must not repeat it.
    bool DrawItemEx(IPluginDrawer *, int, int, int, int, bool) override
    {
        return true;
    }
    int OnMouseEvent(MouseEventType type, int x, int y, void *, int flags) override
    {
        Job job;
        job.request.op = Op::Mouse;
        job.request.item = index;
        job.request.a = type;
        job.request.b = x;
        job.request.c = y;
        job.request.flags = flags;
        owner->Enqueue(std::move(job));
        return 0;
    }
    int OnKeboardEvent(int key, bool ctrl, bool shift, bool alt, void *, int flags) override
    {
        Job job;
        job.request.op = Op::Keyboard;
        job.request.item = index;
        job.request.a = key;
        job.request.b = (ctrl ? 1 : 0) | (shift ? 2 : 0) | (alt ? 4 : 0);
        job.request.flags = flags;
        owner->Enqueue(std::move(job));
        return 0;
    }
};

struct Session::Impl::ProxyPlugin final : ITMPlugin
{
    Impl *owner;
    explicit ProxyPlugin(Impl *p) : owner(p)
    {
    }
    int GetAPIVersion() const override
    {
        std::lock_guard<std::mutex> lock(owner->mutex);
        return owner->snapshot.api;
    }
    IPluginItem *GetItem(int i) override
    {
        return i >= 0 && size_t(i) < owner->items.size() ? owner->items[i].get() : nullptr;
    }
    const wchar_t *GetInfo(PluginInfoIndex i) override
    {
        thread_local std::wstring value;
        std::lock_guard<std::mutex> lock(owner->mutex);
        value = i >= 0 && i < TMI_MAX ? owner->snapshot.info[i] : L"";
        return value.c_str();
    }
    void DataRequired() override
    {
        owner->RefreshTelemetry();
        Job job;
        job.request.op = Op::Refresh;
        job.request.a = 1;
        owner->Enqueue(std::move(job));
    }
    void OnMonitorInfo(const MonitorInfo &info) override
    {
        Job job;
        job.request.op = Op::Monitor;
        job.request.monitor = info;
        owner->Enqueue(std::move(job));
    }
    const wchar_t *GetTooltipInfo() override
    {
        thread_local std::wstring value;
        std::lock_guard<std::mutex> lock(owner->mutex);
        value = owner->snapshot.tooltip;
        if (!owner->last_notice.empty())
            value += L"\r\n" + owner->last_notice;
        if (!owner->healthy)
            value += L"\r\n插件已暂停或隔离进程故障；宿主继续运行。";
        return value.c_str();
    }
    void OnExtenedInfo(ExtendedInfoIndex key, const wchar_t *data) override
    {
        if (key == EI_CONFIG_DIR)
            return; // immutable session configuration, supplied before loading
        const std::wstring text = data ? std::wstring(data, wcsnlen_s(data, 4095)) : std::wstring();
        {
            std::lock_guard<std::mutex> lock(owner->mutex);
            auto found = owner->extended.find(key);
            if (found != owner->extended.end() && found->second == text)
                return;
            owner->extended[key] = text;
        }
        Job job;
        job.request.op = Op::Extended;
        job.request.a = key;
        Copy(job.request.text, text.c_str());
        owner->Enqueue(std::move(job));
    }
    OptionReturn ShowOptionsDialog(void *) override
    {
        Job job;
        job.request.op = Op::Options;
        owner->Enqueue(std::move(job));
        return OR_OPTION_UNCHANGED;
    }
    int GetCommandCount() override
    {
        std::lock_guard<std::mutex> lock(owner->mutex);
        return owner->snapshot.command_count;
    }
    const wchar_t *GetCommandName(int i) override
    {
        thread_local std::wstring value;
        std::lock_guard<std::mutex> lock(owner->mutex);
        value = i >= 0 && unsigned(i) < owner->snapshot.command_count ? owner->snapshot.commands[i] : L"";
        return value.c_str();
    }
    int IsCommandChecked(int i) override
    {
        std::lock_guard<std::mutex> lock(owner->mutex);
        return i >= 0 && unsigned(i) < owner->snapshot.command_count ? owner->snapshot.checked[i] : 0;
    }
    void OnPluginCommand(int i, void *, void *) override
    {
        Job job;
        job.request.op = Op::Command;
        job.request.a = i;
        owner->Enqueue(std::move(job));
    }
};

void Session::Impl::RefreshTelemetry()
{
    if (!source || !active)
        return;
    double values[13]{};
    for (int i = 0; i < 13; ++i)
        values[i] = source->GetMonitorValue(ITrafficMonitor::MonitorItem(i));
    std::lock_guard<std::mutex> lock(mutex);
    std::copy(std::begin(values), std::end(values), std::begin(context.values));
}
bool Session::Impl::Enqueue(Job job)
{
    if (!active || !healthy)
        return false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!active || !healthy)
            return false;
        // Coalesce only in the consecutive run at the tail. Never move a
        // setting ahead of an earlier draw, or a draw ahead of its settings.
        if (job.request.op == Op::Extended)
        {
            const auto current = extended.find(job.request.a);
            if (current == extended.end() || current->second != job.request.text)
                return false;
            for (auto it = queue.rbegin(); it != queue.rend() && it->request.op == Op::Extended; ++it)
                if (it->request.a == job.request.a)
                {
                    *it = std::move(job);
                    SetEvent(queue_event);
                    return true;
                }
        }
        if (job.request.op == Op::Draw)
            job.style = CurrentStyleLocked();
        if (job.request.op == Op::Refresh || job.request.op == Op::Monitor || job.request.op == Op::Draw ||
            job.request.op == Op::Measure)
        {
            for (auto it = queue.rbegin(); it != queue.rend() && it->request.op == job.request.op; ++it)
                if (it->request.item == job.request.item && it->style == job.style)
                {
                    *it = std::move(job);
                    SetEvent(queue_event);
                    return true;
                }
        }
        // At capacity only a final run of one update per configuration key is allowed.
        if (queue.size() >= 64 && job.request.op != Op::Extended)
            return false;
        queue.push_back(std::move(job));
    }
    SetEvent(queue_event);
    return true;
}
bool Session::Impl::Accept(const Snapshot &value)
{
    if (value.error || !Valid(value))
    {
        error = value.error ? value.error : ERROR_INVALID_DATA;
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (have_metadata)
    {
        if (snapshot.count != value.count)
        {
            error = ERROR_REVISION_MISMATCH;
            return false;
        }
        for (unsigned i = 0; i < value.count; ++i)
            if (wcscmp(snapshot.items[i].id, value.items[i].id) != 0)
            {
                error = ERROR_REVISION_MISMATCH;
                return false;
            }
    }
    snapshot = value;
    have_metadata = true;
    if (value.notice_sequence != notice_sequence)
    {
        notice_sequence = value.notice_sequence;
        if (value.notice[0])
        {
            if (notices.size() >= 16)
                notices.pop_front();
            last_notice = value.notice;
            notices.push_back({value.notice, false});
        }
    }
    return true;
}
void Session::Impl::Start()
{
    if (supervisor.joinable())
        return;
    if (!stop_event)
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!queue_event)
        queue_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stop_event || !queue_event)
    {
        error = GetLastError();
        active = false;
        return;
    }
    ResetEvent(stop_event);
    ResetEvent(queue_event);
    error = 0;
    healthy = false;
    active = true;
    {
        std::lock_guard<std::mutex> lock(mutex);
        initialization_done = false;
        queue.clear();
        frames.clear();
        measured_fonts.clear();
        notice_sequence = 0;
    }
    supervisor = std::thread([this] { Loop(); });
}
void Session::Impl::Stop()
{
    active = false;
    SetEvent(stop_event);
    if (supervisor.joinable())
        supervisor.join();
    healthy = false;
    std::lock_guard<std::mutex> lock(mutex);
    queue.clear();
    frames.clear();
    Close(stop_event);
    Close(queue_event);
}

void Session::Impl::Loop()
{
    HANDLE mapping = nullptr, request_event = nullptr, response_event = nullptr, parent = nullptr, job_object = nullptr,
           process = nullptr;
    Shared *shared = nullptr;
    bool idle = true;
    auto fail = [this](unsigned code) {
        error = code ? code : ERROR_PROCESS_ABORTED;
        healthy = false;
    };
    auto wait_response = [&](DWORD timeout) -> bool {
        HANDLE events[] = {stop_event, process, response_event};
        const ULONGLONG deadline = GetTickCount64() + timeout;
        for (unsigned callbacks = 0; callbacks < 128; ++callbacks)
        {
            const auto now = GetTickCount64();
            if (now >= deadline)
            {
                fail(ERROR_TIMEOUT);
                return false;
            }
            const DWORD result = WaitForMultipleObjects(3, events, FALSE, DWORD(deadline - now));
            if (result == WAIT_OBJECT_0 + 2)
            {
                if (shared && shared->callback_pending == 1)
                {
                    if (!Terminated(shared->callback_key) || !Terminated(shared->callback_section) ||
                        (shared->callback_kind != 1 && shared->callback_kind != 2))
                    {
                        fail(ERROR_INVALID_DATA);
                        return false;
                    }
                    shared->callback_result[0] = 0;
                    if (source)
                    {
                        std::lock_guard<std::mutex> guard(host_text_callbacks);
                        if (shared->callback_kind == 1)
                            Copy(shared->callback_result,
                                 source->GetStringRes(shared->callback_key, shared->callback_section));
                        else if (shared->callback_item >= 0 && shared->callback_item < 13)
                            Copy(shared->callback_result,
                                 source->GetMonitorValueString(ITrafficMonitor::MonitorItem(shared->callback_item),
                                                               shared->callback_main));
                    }
                    if (InterlockedCompareExchange(&shared->callback_pending, 2, 1) != 1 || !SetEvent(request_event))
                    {
                        fail(ERROR_INVALID_DATA);
                        return false;
                    }
                    continue;
                }
                if (shared && shared->callback_pending != 0)
                {
                    fail(ERROR_INVALID_DATA);
                    return false;
                }
                idle = true;
                return true;
            }
            if (result == WAIT_TIMEOUT)
                fail(ERROR_TIMEOUT);
            else if (result != WAIT_OBJECT_0)
                fail(shared && shared->snapshot.error ? shared->snapshot.error : ERROR_PROCESS_ABORTED);
            return false;
        }
        fail(ERROR_BUFFER_OVERFLOW);
        return false;
    };
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0, sizeof(Shared), nullptr);
    request_event = CreateEventW(&attributes, FALSE, FALSE, nullptr);
    response_event = CreateEventW(&attributes, FALSE, FALSE, nullptr);
    parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, GetCurrentProcessId());
    job_object = CreateJobObjectW(nullptr, nullptr);
    if (!mapping || !request_event || !response_event || !parent || !job_object)
        fail(GetLastError());
    else
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_object, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            fail(GetLastError());
        else
            shared = static_cast<Shared *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        if (!shared && !error)
            fail(GetLastError());
    }
    if (shared && !error)
    {
        new (shared) Shared{};
        shared->owner_pid = GetCurrentProcessId();
        shared->cookie = GetTickCount64() ^ uintptr_t(shared) ^ GetCurrentProcessId();
        if (!shared->cookie)
            shared->cookie = 1;
        Copy(shared->plugin, dll.c_str());
        {
            std::lock_guard<std::mutex> lock(mutex);
            shared->host = context;
        }
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        bool list_ready = bytes && InitializeProcThreadAttributeList(list, 1, 0, &bytes);
        HANDLE inherited[] = {mapping, request_event, response_event, parent};
        if (!list_ready || !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                      sizeof(inherited), nullptr, nullptr))
            fail(GetLastError());
        else
        {
            std::wstring command = L"\"" + executable + L"\" --plugin-worker";
            for (HANDLE handle : inherited)
                command += L" " + std::to_wstring(uintptr_t(handle));
            command += L" " + std::to_wstring(shared->cookie);
            std::vector<wchar_t> args(command.begin(), command.end());
            args.push_back(0);
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof(startup);
            startup.lpAttributeList = list;
            PROCESS_INFORMATION info{};
            if (!CreateProcessW(executable.c_str(), args.data(), nullptr, nullptr, TRUE,
                                EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr,
                                &startup.StartupInfo, &info))
                fail(GetLastError());
            else
            {
                process = info.hProcess;
                pid = info.dwProcessId;
                if (!AssignProcessToJobObject(job_object, process))
                    fail(GetLastError());
                else
                    ResumeThread(info.hThread);
                CloseHandle(info.hThread);
            }
        }
        if (list_ready)
            DeleteProcThreadAttributeList(list);
        if (!error && wait_response(1800) && Accept(shared->snapshot))
        {
            // Restore plugin settings before accepting any new requests.
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto &value : extended)
            {
                Job job;
                job.request.op = Op::Extended;
                job.request.a = value.first;
                Copy(job.request.text, value.second.c_str());
                queue.push_back(std::move(job));
            }
            if (!queue.empty())
                SetEvent(queue_event);
            healthy = true;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        initialization_done = true;
    }
    initialized.notify_all();
    while (healthy && active)
    {
        HANDLE events[] = {stop_event, process, queue_event};
        DWORD result = WaitForMultipleObjects(3, events, FALSE, INFINITE);
        if (result != WAIT_OBJECT_0 + 2)
        {
            if (result != WAIT_OBJECT_0)
                fail(ERROR_PROCESS_ABORTED);
            break;
        }
        Job next;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (queue.empty())
                continue;
            next = std::move(queue.front());
            queue.pop_front();
            if (!queue.empty())
                SetEvent(queue_event);
            shared->host = context;
        }
        shared->request = next.request;
        shared->pixel_width = shared->pixel_height = 0;
        if (!next.pixels.empty())
            memcpy(shared->pixels, next.pixels.data(), next.pixels.size() * 4);
        idle = false;
        SetEvent(request_event);
        if (!wait_response(next.request.op == Op::Options ? 120000 : 750) || !Accept(shared->snapshot))
            break;
        if (next.request.op == Op::Options)
        {
            if (shared->result == ITMPlugin::OR_OPTION_CHANGED)
                Notify(L"插件设置已更新。", true);
            else if (shared->result == ITMPlugin::OR_OPTION_NOT_PROVIDED)
                Notify(L"此插件未提供选项设置对话框。");
        }
        if (next.request.op == Op::Draw && shared->pixel_width == next.request.width &&
            shared->pixel_height == next.request.height && next.request.width > 0 && next.request.height > 0 &&
            next.request.width <= int(kWidth) && next.request.height <= int(kHeight))
        {
            Frame frame;
            frame.width = next.request.width;
            frame.height = next.request.height;
            frame.dark = next.request.dark;
            frame.font = next.request.font;
            frame.background = next.request.background;
            frame.foreground = next.request.foreground;
            frame.style = next.style;
            frame.pixels.assign(shared->pixels, shared->pixels + size_t(frame.width) * frame.height);
            std::lock_guard<std::mutex> lock(mutex);
            frames[{next.request.item, next.style.taskbar}] = std::move(frame);
        }
    }
    healthy = false;
    if (error)
    {
        const auto slash = dll.find_last_of(L"\\/");
        Notify(L"插件 " + dll.substr(slash == std::wstring::npos ? 0 : slash + 1) +
               L" 的隔离进程已停止，宿主继续运行。错误码 " + std::to_wstring(error.load()));
    }
    if (process)
    {
        if (!idle && !active)
        {
            HANDLE ending[] = {process, response_event};
            if (WaitForMultipleObjects(2, ending, FALSE, 500) == WAIT_OBJECT_0 + 1)
                idle = true;
        }
        if (idle && active == false && WaitForSingleObject(process, 0) != WAIT_OBJECT_0 && shared)
        {
            shared->request = {};
            shared->request.op = Op::Stop;
            SetEvent(request_event);
            WaitForSingleObject(process, 500);
        }
        if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0)
            TerminateProcess(process, error ? error.load() : 0);
        WaitForSingleObject(process, 2000);
    }
    Close(job_object);
    Close(process);
    pid = 0;
    if (shared)
        UnmapViewOfFile(shared);
    Close(mapping);
    Close(request_event);
    Close(response_event);
    Close(parent);
}

void Session::Impl::RequestDraw(unsigned index, HDC dc, int x, int y, int w, int h, bool dark)
{
    if (!active || !healthy || !dc || w <= 0 || h <= 0 || w > int(kWidth) || h > int(kHeight))
        return;
    Job job;
    auto &request = job.request;
    request.op = Op::Draw;
    request.item = index;
    request.width = w;
    request.height = h;
    request.dark = dark;
    request.background = GetBkColor(dc);
    request.foreground = GetTextColor(dc);
    GetObjectW(GetCurrentObject(dc, OBJ_FONT), sizeof(request.font), &request.font);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HDC memory = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits && memory)
    {
        HGDIOBJ old = SelectObject(memory, bitmap);
        BitBlt(memory, 0, 0, w, h, dc, x, y, SRCCOPY);
        GdiFlush();
        job.pixels.assign(static_cast<uint32_t *>(bits), static_cast<uint32_t *>(bits) + size_t(w) * h);
        SelectObject(memory, old);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (memory)
        DeleteDC(memory);
    if (!job.pixels.empty())
        Enqueue(std::move(job));
}
void Session::Impl::Blit(unsigned index, HDC dc, int x, int y, int w, int h, bool dark)
{
    Frame frame;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto style = CurrentStyleLocked();
        auto it = frames.find({index, style.taskbar});
        if (it != frames.end() && it->second.style == style)
            frame = it->second;
    }
    LOGFONTW font{};
    GetObjectW(GetCurrentObject(dc, OBJ_FONT), sizeof(font), &font);
    if (!healthy || frame.width != w || frame.height != h || frame.dark != int(dark) ||
        frame.background != GetBkColor(dc) || frame.foreground != GetTextColor(dc) || !SameFont(frame.font, font))
        return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, x, y, w, h, 0, 0, 0, h, frame.pixels.data(), &info, DIB_RGB_COLORS);
}

Session::Session() : impl_(std::make_unique<Impl>())
{
}
Session::~Session()
{
    Stop();
    Close(impl_->stop_event);
    Close(impl_->queue_event);
}
std::shared_ptr<Session> Session::Start(const std::wstring &executable, const std::wstring &dll,
                                        const std::wstring &config_dir, ITrafficMonitor *host, unsigned timeout)
{
    auto session = std::shared_ptr<Session>(new Session());
    auto &state = *session->impl_;
    state.executable = executable;
    state.dll = dll;
    state.config = config_dir;
    state.source = host;
    Copy(state.context.config, config_dir.c_str());
    if (host)
    {
        Copy(state.context.version, host->GetVersion());
        state.context.language = host->GetLanguageId();
        state.context.color = host->GetThemeColor();
        state.context.main_dpi = host->GetDPI(ITrafficMonitor::DPI_MAIN_WND);
        state.context.taskbar_dpi = host->GetDPI(ITrafficMonitor::DPI_TASKBAR);
        Copy(state.context.memory_label, host->GetStringRes(L"IDS_MEMORY_USAGE", L"text"));
        Copy(state.context.locale, host->GetStringRes(L"BCP_47", L"general"));
    }
    state.Start();
    {
        std::unique_lock<std::mutex> lock(state.mutex);
        state.initialized.wait_for(lock, std::chrono::milliseconds((std::min)(timeout, 3000u)),
                                   [&] { return state.initialization_done; });
    }
    if (!state.healthy)
    {
        state.Stop();
        return session;
    }
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (unsigned i = 0; i < state.snapshot.count; ++i)
            state.items.push_back(std::make_unique<Impl::ProxyItem>(&state, i, state.snapshot.items[i]));
    }
    state.proxy = std::make_unique<Impl::ProxyPlugin>(&state);
    return session;
}
ITMPlugin *Session::Plugin() const
{
    return impl_->proxy.get();
}
bool Session::Healthy() const
{
    return impl_->healthy;
}
unsigned Session::ErrorCode() const
{
    return impl_->error;
}
std::wstring Session::ErrorText() const
{
    if (Healthy())
        return L"隔离进程运行中";
    if (ErrorCode())
        return L"隔离进程故障，错误码 " + std::to_wstring(ErrorCode());
    return impl_->active ? L"隔离进程启动中" : L"已暂停（无插件驻留进程）";
}
void Session::Stop()
{
    impl_->Stop();
}
void Session::Resume()
{
    if (!impl_->proxy)
        return;
    impl_->Stop();
    impl_->Start();
}
void Session::RefreshHostContext()
{
    auto *source = impl_->source;
    if (!source || !impl_->active)
        return;
    const int main_dpi = (std::max)(48, (std::min)(768, source->GetDPI(ITrafficMonitor::DPI_MAIN_WND)));
    const int taskbar_dpi = (std::max)(48, (std::min)(768, source->GetDPI(ITrafficMonitor::DPI_TASKBAR)));
    const auto color = source->GetThemeColor();
    const auto language = source->GetLanguageId();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->context.main_dpi = main_dpi;
    impl_->context.taskbar_dpi = taskbar_dpi;
    impl_->context.color = color;
    impl_->context.language = language;
}
bool Session::TakeNotice(Notice &notice)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->notices.empty())
        return false;
    notice = std::move(impl_->notices.front());
    impl_->notices.pop_front();
    return true;
}
unsigned long Session::WorkerPid() const
{
    return impl_->pid;
}
} // namespace tbpp_plugins

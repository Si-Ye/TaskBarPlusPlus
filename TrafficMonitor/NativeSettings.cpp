// Native Windows settings surface. All actions reuse the host controller.
#include "stdafx.h"
#include "TrafficMonitor.h"
#include "TrafficMonitorDlg.h"
#include "FluentTheme.h"
#include <dwmapi.h>
#include <algorithm>
#undef min
#undef max
#include "../include/NativeDrawing.h"

namespace
{
using tbpp::fill;
using tbpp::label;
using tbpp::PaintBuffer;
using tbpp::surface;

enum Option
{
    Monitor = 5001,
    ShowBar,
    Items,
    Align,
    Rows,
    Compact,
    Refresh,
    Sensors,
    Counters,
    Shared,
    Readings,
    Picker,
    NewPrompt,
    Hotkeys,
    KeyChoice,
    Capture,
    Storage,
    ClickOpensPrompts,
    FontStyle,
    Spacing,
    UsageLimit,
    TempLimit,
    Appearance,
    Plugins,
    Network,
    History,
    Classic,
    About,
    Nav = 5200
};
struct Entry
{
    int id;
    const wchar_t *icon;
    const wchar_t *name;
    const wchar_t *description;
};
struct Section
{
    const wchar_t *name;
    const wchar_t *icon;
    const wchar_t *title;
    std::vector<Entry> controls;
};
const Section pages[] = {{L"任务栏",
                          L"\xe7f4",
                          L"任务栏与监控",
                          {{Monitor, L"\xe9d9", L"启用监控", L"暂停时释放基础采集资源，保留托盘入口"},
                           {ShowBar, L"\xe8a7", L"在任务栏中显示", L"自动避让系统按钮，可用空间不足时收起"},
                           {Items, L"\xe8fd", L"显示指标和排序", L"选择网速、负载、显存、温度、功耗或插件"},
                           {Align, L"\xe8e4", L"优先位置", L"按任务栏上的实际可用空间定位"},
                           {Rows, L"\xe80a", L"网格布局", L"按字体高度和可用空间调整行数"},
                           {Compact, L"\xe73f", L"空间不足时压缩间距", L"优先保留更多指标"},
                           {Refresh, L"\xe72c", L"刷新周期", L"基础监控和高级采集共用此周期"}}},
                         {L"传感器",
                          L"\xe950",
                          L"传感器",
                          {{Sensors, L"\xe9d9", L"高级采集", L"仅在查看读数或显示相关指标时运行独立进程"},
                           {Counters, L"\xe7f4", L"GPU 采集", L"仅在插电且确认显卡直连时采集负载"},
                           {Shared, L"\xe945", L"读取 HWiNFO 共享数据", L"使用已有的传感器共享内存，获取温度和功耗"},
                           {Readings, L"\xe8fd", L"选择要显示的指标", L"加入任务栏或调整顺序"}}},
                         {L"提示词",
                          L"\xf0e3",
                          L"提示词库",
                          {{Picker, L"\xe721", L"打开快捷面板", L"搜索后用方向键选择，按 Enter 粘贴或复制"},
                           {NewPrompt, L"\xe710", L"新建提示词", L"支持 Markdown、变量、标签和自动保存"},
                           {Hotkeys, L"\xe765", L"启用全局快捷键", L"关闭后注销快捷键并收起由宿主打开的面板"},
                           {ClickOpensPrompts, L"\xe962", L"单击任务栏监控打开面板", L"双击仍执行原来的操作"},
                           {KeyChoice, L"\xe92e", L"呼出面板", L"再次按下可唤回已打开的面板"},
                           {Capture, L"\xe8c8", L"保存所选文本", L"在目标应用选中文本后按快捷键"},
                           {Storage, L"\xe8b7", L"数据管理", L"在面板的更多菜单中导入、导出、备份或恢复"}}},
                         {L"外观",
                          L"\xe790",
                          L"外观与阈值",
                          {{FontStyle, L"\xe8d2", L"任务栏字体和颜色", L"打开任务栏详细设置，调整字体、颜色和透明度"},
                           {Spacing, L"\xe8e7", L"项目间距", L"以设备独立像素计"},
                           {UsageLimit, L"\xe9d9", L"使用率高亮", L"CPU、显卡、内存或硬盘达到阈值时高亮"},
                           {TempLimit, L"\xe9ca", L"温度高亮", L"对已启用的温度读数生效"},
                           {Appearance, L"\xe771", L"跟随系统深浅色", L"自动切换任务栏配色"}}},
                         {L"更多",
                          L"\xe713",
                          L"更多设置",
                          {{Classic, L"\xe713", L"高级选项", L"常规、启动、语言、网络和兼容设置"},
                           {Plugins, L"\xea86", L"插件管理", L"原生插件默认在独立进程运行"},
                           {Network, L"\xe839", L"网络连接", L"查看当前连接和流量"},
                           {History, L"\xe81c", L"历史流量", L"查看每天的网络用量"},
                           {About, L"\xe946", L"关于", L"版本、原作者和上游项目信息"}}}};

class SettingsWindow
{
    HWND window{};
    CTrafficMonitorDlg &host;
    int page = 0, dpi = 96, hot = 0;
    int width = 0, height = 0, left = 0, rowH = 0;
    HFONT body{}, smallFont{}, heading{}, icon{}, arrow{};
    COLORREF base{}, card{}, text{}, detail{}, line{}, hover{}, accent{}, active{};
    bool contrast = false, dark = false;
    int px(int x) const { return MulDiv(x, dpi, 96); }
    HWND item(int id) const { return ::GetDlgItem(window, id); }

    void freeFonts()
    {
        for (HFONT font : {body, smallFont, heading, icon, arrow})
            if (font)
                DeleteObject(font);
    }
    void updateStyle()
    {
        auto &theme = CFluentTheme::Instance();
        theme.Refresh();
        contrast = theme.IsHighContrast();
        dark = theme.IsDark();
        const auto &c = theme.Colors();
        base = contrast ? GetSysColor(COLOR_WINDOW) : (dark ? RGB(32, 32, 32) : RGB(243, 243, 243));
        text = contrast ? GetSysColor(COLOR_WINDOWTEXT) : c.text;
        detail = contrast ? text : (dark ? RGB(194, 194, 194) : RGB(91, 91, 91));
        line = contrast ? text : (dark ? RGB(56, 56, 56) : RGB(228, 228, 228));
        card = contrast ? base : c.control_bg;
        hover = contrast ? GetSysColor(COLOR_HIGHLIGHT) : (dark ? RGB(52, 52, 52) : RGB(248, 248, 248));
        accent = contrast ? GetSysColor(COLOR_HIGHLIGHT) : c.accent;
        active = contrast ? GetSysColor(COLOR_HIGHLIGHT) : CFluentTheme::Blend(base, text, 0.064);
        theme.ApplyTitleBar(window, dark && !contrast);
        theme.ApplyWindowCorner(window);
        DWM_SYSTEMBACKDROP_TYPE type = contrast ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
        DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof(type));
        dpi = ::GetDpiForWindow(window);
        if (dpi < 48)
            dpi = 96;
        freeFonts();
        auto font = [&](int size, bool symbol = false, bool bold = false) {
            return CreateFontW(-px(size), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                               symbol ? L"Segoe Fluent Icons" : L"Microsoft YaHei UI");
        };
        body = font(14);
        smallFont = font(12);
        heading = font(25, false, true);
        icon = font(18, true);
        arrow = font(13, true);
    }

    static LRESULT CALLBACK buttonProc(HWND child, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ctx)
    {
        auto *self = reinterpret_cast<SettingsWindow *>(ctx);
        if (msg == WM_MOUSEMOVE && self->hot != static_cast<int>(id))
        {
            self->hot = static_cast<int>(id);
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, child, 0};
            TrackMouseEvent(&track);
            InvalidateRect(child, nullptr, FALSE);
        }
        if (msg == WM_MOUSELEAVE)
        {
            self->hot = 0;
            InvalidateRect(child, nullptr, FALSE);
        }
        if (msg == WM_NCDESTROY)
            RemoveWindowSubclass(child, buttonProc, id);
        return DefSubclassProc(child, msg, wp, lp);
    }
    void createButton(int id, const wchar_t *name)
    {
        auto child =
            CreateWindowExW(0, L"BUTTON", name, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, window,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), AfxGetInstanceHandle(), nullptr);
        if (child)
            SetWindowSubclass(child, buttonProc, id, reinterpret_cast<DWORD_PTR>(this));
    }
    void fitWindow(RECT *suggested = nullptr)
    {
        POINT pt{};
        if (suggested)
            pt = {suggested->left, suggested->top};
        else
            GetCursorPos(&pt);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT &work = mi.rcWork;
        const int w = std::min<int>(px(790), work.right - work.left - px(16));
        const int h = std::min<int>(px(646), work.bottom - work.top - px(16));
        int x = suggested ? suggested->left : (work.left + work.right - w) / 2;
        int y = suggested ? suggested->top : (work.top + work.bottom - h) / 2;
        SetWindowPos(window, nullptr, std::clamp<int>(x, work.left, work.right - w),
                     std::clamp<int>(y, work.top, work.bottom - h), w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
    }
    void layout()
    {
        RECT rc{};
        GetClientRect(window, &rc);
        width = rc.right;
        height = rc.bottom;
        left = std::min<int>(px(189), width / 4);
        rowH = std::min<int>(px(72), (height - px(91)) / 7);
        for (int i = 0; i < static_cast<int>(std::size(pages)); ++i)
        {
            SetWindowPos(item(Nav + i), nullptr, px(9), px(64 + i * 46), left - px(20), px(41),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
            int y = px(72);
            for (const auto &entry : pages[i].controls)
            {
                HWND h = item(entry.id);
                if (i != page)
                {
                    ::ShowWindow(h, SW_HIDE);
                    continue;
                }
                SetWindowPos(h, nullptr, left + px(18), y, width - left - px(44), rowH - px(4),
                             SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
                y += rowH;
            }
        }
        updateLabels();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    bool isSwitch(int id, bool &checked) const
    {
        const auto &mod = theApp.m_module_data;
        const auto &bar = theApp.m_taskbar_data;
        switch (id)
        {
        case Monitor:
            checked = mod.monitor_enabled;
            break;
        case ShowBar:
            checked = theApp.m_cfg_data.m_show_task_bar_wnd;
            break;
        case Compact:
            checked = bar.taskbar_compress_spacing;
            break;
        case Sensors:
            checked = mod.advanced_sensors_enabled;
            break;
        case Shared:
            checked = mod.hwinfo_shared_enabled;
            break;
        case Hotkeys:
            checked = mod.prompt_library_enabled;
            break;
        case ClickOpensPrompts:
            checked = mod.click_opens_prompts;
            break;
        case Appearance:
            checked = bar.auto_adapt_light_theme;
            break;
        default:
            return false;
        }
        return true;
    }
    std::wstring value(int id) const
    {
        const auto &bar = theApp.m_taskbar_data;
        bool checked{};
        if (isSwitch(id, checked))
            return checked ? L"开" : L"关";
        switch (id)
        {
        case Align:
            return bar.tbar_wnd_on_left ? L"最左可用区" : L"通知区旁";
        case Rows:
            return bar.horizontal_arrange ? L"单行" : (bar.taskbar_max_rows == 3 ? L"最多三行" : L"双行");
        case Refresh:
            return std::to_wstring(theApp.m_general_data.monitor_time_span) + L" ms";
        case Counters:
            return theApp.m_module_data.gpu_auto_enabled ? L"自动保护" :
                   (theApp.m_module_data.gpu_counters_enabled ? L"全部显卡" : L"关闭");
        case Spacing:
            return std::to_wstring(bar.item_space) + L" px";
        case UsageLimit:
            return bar.usage_alert ? std::to_wstring(bar.usage_alert) + L"%" : L"关闭";
        case TempLimit:
            return bar.temperature_alert ? std::to_wstring(bar.temperature_alert) + L" °C" : L"关闭";
        case KeyChoice:
            return theApp.m_module_data.prompt_library_hotkey;
        case Capture:
            return L"Ctrl+Alt+Shift+P";
        default:
            return {};
        }
    }
    std::wstring gpuHint() const
    {
        const auto &mod = theApp.m_module_data;
        if (mod.gpu_counters_enabled) return L"允许读取负载和显存，可能唤醒独显";
        if (!mod.gpu_auto_enabled) return L"不查询 GPU 负载和显存";
        if (theApp.m_gpu.Value() >= 0)
            return std::wstring(L"仅插电直连时采集负载  ·  ") + theApp.GpuState().GetString();
        return theApp.GpuState().GetString();
    }
    void updateGpuLabel()
    {
        auto control = item(Counters);
        std::wstring name = L"GPU 采集  " + value(Counters) + L"  " + gpuHint();
        wchar_t previous[160]{};
        GetWindowTextW(control, previous, _countof(previous));
        if (name != previous)
        {
            SetWindowTextW(control, name.c_str());
            InvalidateRect(control, nullptr, FALSE);
        }
    }
    void updateLabels()
    {
        for (const auto &e : pages[page].controls)
        {
            if (e.id == Counters)
            {
                updateGpuLabel();
                continue;
            }
            std::wstring name = e.name;
            auto state = value(e.id);
            if (!state.empty())
                name += L"  " + state;
            SetWindowTextW(item(e.id), name.c_str());
        }
    }

    void drawControl(const DRAWITEMSTRUCT &dis)
    {
        int id = dis.CtlID;
        RECT r = dis.rcItem;
        PaintBuffer buffer(dis.hDC, r);
        HDC dc = buffer.dc();
        fill(dc, r, base);
        int w = r.right, h = r.bottom;
        bool over = hot == id || (dis.itemState & ODS_SELECTED);
        if (id >= Nav && id < Nav + static_cast<int>(std::size(pages)))
        {
            bool selected = page == id - Nav;
            auto &s = pages[id - Nav];
            COLORREF bg = selected ? active : (over ? hover : base);
            COLORREF fg = contrast && (over || selected) ? GetSysColor(COLOR_HIGHLIGHTTEXT) : text;
            if (selected || over)
                surface(dc, r, px(5), bg, bg);
            if (selected)
                surface(dc, {0, h / 2 - px(9), px(3), h / 2 + px(9)}, px(1), accent, accent);
            label(dc, icon, fg, s.icon, {px(4), 0, px(44), h}, DT_CENTER);
            label(dc, body, fg, s.name, {px(47), 0, w - px(6), h});
        }
        else
        {
            const Entry *row = nullptr;
            for (const auto &e : pages[page].controls)
                if (e.id == id)
                    row = &e;
            if (!row)
                return;
            auto bg = over ? hover : card;
            auto fg = over && contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : text;
            auto sub = over && contrast ? fg : detail;
            surface(dc, r, px(5), bg, line);
            label(dc, icon, fg, row->icon, {px(5), 0, px(51), h}, DT_CENTER);
            auto info = value(id);
            int right = w - px(42);
            bool checked{};
            if (isSwitch(id, checked))
            {
                int x = w - px(58), mid = h / 2;
                auto track = checked ? accent : bg;
                auto thumb = checked ? (dark ? RGB(16, 16, 16) : RGB(255, 255, 255)) : sub;
                surface(dc, {x, mid - px(10), x + px(40), mid + px(10)}, px(10), track, checked ? track : sub);
                int knob = x + px(checked ? 30 : 10);
                int radius = px(over ? 7 : 6);
                surface(dc, {knob - radius, mid - radius, knob + radius, mid + radius}, radius, thumb, thumb);
                label(dc, body, fg, info, {x - px(40), 0, x - px(10), h}, DT_RIGHT);
                right = x - px(37);
            }
            else if (info.empty())
            {
                label(dc, arrow, sub, L"\xe76c", {right, 0, w - px(11), h}, DT_CENTER);
            }
            else
            {
                const bool capture = id == Capture;
                int choiceWidth = px((capture || id == KeyChoice) ? 164 : 128);
                int x = w - px(16) - choiceWidth;
                if (!capture)
                {
                    surface(dc, {x, h / 2 - px(16), w - px(16), h / 2 + px(16)}, px(4), bg,
                            contrast ? fg : CFluentTheme::Blend(bg, fg, .21));
                    label(dc, arrow, sub, L"\xe70d", {w - px(44), 0, w - px(23), h}, DT_CENTER);
                }
                label(dc, body, fg, info, {x + px(10), 0, w - px(capture ? 19 : 48), h}, capture ? DT_RIGHT : DT_LEFT);
                right = x - px(8);
            }
            auto gpuInfo = id == Counters ? gpuHint() : std::wstring();
            const wchar_t *hint = id == Counters ? gpuInfo.c_str() : row->description;
            if (theApp.m_module_data.prompt_library_enabled)
            {
                if (id == KeyChoice && !theApp.PromptHotkeyActive())
                    hint = L"快捷键不可用，请选择其他组合";
                if (id == Capture && !theApp.CaptureHotkeyActive())
                    hint = L"快捷键已占用，可从托盘菜单保存";
            }
            int start = px(53);
            bool compact = h < px(48);
            label(dc, body, fg, row->name, {start, 0, right, compact ? h : h - px(19)});
            if (!compact)
                label(dc, smallFont, sub, hint, {start, px(22), right, h});
        }
        if ((dis.itemState & ODS_FOCUS) && !(dis.itemState & ODS_NOFOCUSRECT))
        {
            InflateRect(&r, -px(4), -px(4));
            DrawFocusRect(dc, &r);
        }
    }

    void paint(HDC target)
    {
        PaintBuffer buffer(target, {0, 0, width, height});
        auto dc = buffer.dc();
        fill(dc, {0, 0, width, height}, base);
        label(dc, body, text, L"TaskBarPlusPlus", {px(22), 0, left, px(58)});
        label(dc, heading, text, pages[page].title, {left + px(21), 0, width - px(20), px(69)});
        if (page != 1)
            return;
        int y = px(72) + rowH * 4 + px(9);
        label(dc, body, text, L"当前读数", {left + px(20), y, width - px(26), y + px(24)});
        y += px(30);
        const int col = (width - left - px(44)) / 2;
        const int lineH = std::min<int>(px(30), (height - y - px(10)) / 5);
        for (int i = 0; i < static_cast<int>(std::size(SensorFields)); ++i)
        {
            const auto &field = SensorFields[i];
            int x = left + px(21) + (i / 5) * col;
            int top = y + (i % 5) * lineH;
            int split = x + col / 2;
            label(dc, smallFont, detail, field.title, {x, top, split, top + lineH});
            label(dc, smallFont, text, theApp.SensorState(field).GetString(),
                  {split, top, x + col - px(17), top + lineH}, DT_RIGHT);
        }
    }

    int choose(int id, std::initializer_list<std::wstring> values)
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return -1;
        UINT choice = 1;
        auto current = value(id);
        for (const auto &label : values)
        {
            UINT flags = MF_STRING | (label == current ? MF_CHECKED : 0);
            AppendMenuW(menu, flags, choice++, id == Counters && label == L"全部显卡" ?
                        L"全部显卡（可能唤醒独显）" : label.c_str());
        }
        RECT r{};
        GetWindowRect(item(id), &r);
        int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_RIGHTBUTTON,
                                  r.right - px(16), r.bottom, 0, window, nullptr);
        DestroyMenu(menu);
        return pick - 1;
    }

    void showPage(int next)
    {
        page = next;
        theApp.SetSensorInspector(page == 1);
        if (page == 1)
            SetTimer(window, 1, 1000, nullptr);
        else
            KillTimer(window, 1);
        layout();
        SetFocus(item(Nav + page));
    }

    void act(int id)
    {
        if (id >= Nav && id < Nav + static_cast<int>(std::size(pages)))
        {
            showPage(id - Nav);
            return;
        }
        auto &modules = theApp.m_module_data;
        auto &bar = theApp.m_taskbar_data;
        int n = -1;
        switch (id)
        {
        case IDCANCEL:
        case IDOK:
            EndDialog(window, IDCANCEL);
            return;
        case Monitor:
            host.SetMonitoring(!modules.monitor_enabled);
            break;
        case ShowBar:
            host.SendMessage(WM_COMMAND, ID_SHOW_TASK_BAR_WND);
            break;
        case Items:
        case Readings:
        case Classic:
        case FontStyle:
        case Network:
        case History:
        case Plugins:
        case About:
            EndDialog(window, id);
            return;
        case Align:
            n = choose(id, {L"最左可用区", L"通知区旁"});
            if (n < 0)
                return;
            bar.tbar_wnd_on_left = n == 0;
            bar.tbar_wnd_snap = false;
            bar.window_offset_left = 0;
            break;
        case Rows:
            n = choose(id, {L"单行", L"双行", L"最多三行"});
            if (n < 0)
                return;
            bar.horizontal_arrange = n == 0;
            bar.taskbar_max_rows = n == 2 ? 3 : 2;
            break;
        case Refresh: {
            constexpr int periods[] = {250, 500, 1000, 2000, 5000, 10000, 30000};
            n = choose(id, {L"250 ms", L"500 ms", L"1000 ms", L"2000 ms", L"5000 ms", L"10000 ms", L"30000 ms"});
            if (n < 0)
                return;
            theApp.m_general_data.monitor_time_span = periods[n];
            break;
        }
        case Spacing: {
            constexpr int spaces[] = {0, 2, 4, 6, 8, 12, 16, 24, 32};
            n = choose(id, {L"0 px", L"2 px", L"4 px", L"6 px", L"8 px", L"12 px", L"16 px", L"24 px", L"32 px"});
            if (n < 0)
                return;
            bar.item_space = spaces[n];
            break;
        }
        case UsageLimit: {
            constexpr int thresholds[] = {0, 60, 70, 80, 85, 90, 95, 100};
            n = choose(id, {L"关闭", L"60%", L"70%", L"80%", L"85%", L"90%", L"95%", L"100%"});
            if (n < 0)
                return;
            bar.usage_alert = thresholds[n];
            break;
        }
        case TempLimit: {
            constexpr int thresholds[] = {0, 60, 70, 75, 80, 85, 90, 95, 100};
            n = choose(id, {L"关闭", L"60 °C", L"70 °C", L"75 °C", L"80 °C", L"85 °C", L"90 °C", L"95 °C", L"100 °C"});
            if (n < 0)
                return;
            bar.temperature_alert = thresholds[n];
            break;
        }
        case Compact:
            bar.taskbar_compress_spacing = !bar.taskbar_compress_spacing;
            break;
        case Appearance:
            bar.auto_adapt_light_theme = !bar.auto_adapt_light_theme;
            break;
        case Sensors:
            modules.advanced_sensors_enabled = !modules.advanced_sensors_enabled;
            break;
        case Counters:
            n = choose(id, {L"自动保护", L"关闭", L"全部显卡"});
            if (n < 0) return;
            modules.gpu_auto_enabled = n == 0;
            modules.gpu_counters_enabled = n == 2;
            break;
        case Shared:
            modules.hwinfo_shared_enabled = !modules.hwinfo_shared_enabled;
            break;
        case Picker:
        case Storage:
            theApp.OpenPromptLibrary(false);
            return;
        case NewPrompt:
            theApp.OpenPromptLibrary(false, true);
            return;
        case Capture:
            theApp.OpenPromptLibrary(true);
            return;
        case Hotkeys:
            theApp.ApplyPromptLibraryEnabled(!modules.prompt_library_enabled, true);
            break;
        case ClickOpensPrompts:
            modules.click_opens_prompts = !modules.click_opens_prompts;
            break;
        case KeyChoice: {
            const wchar_t *const keys[] = {L"Ctrl+Alt+Space", L"Ctrl+Alt+P", L"Ctrl+Shift+P", L"Ctrl+Alt+J", L"Alt+F9"};
            n = choose(id, {keys[0], keys[1], keys[2], keys[3], keys[4]});
            if (n < 0)
                return;
            modules.prompt_library_hotkey = keys[n];
            theApp.ApplyPromptLibraryEnabled(true, true);
            break;
        }
        default:
            return;
        }
        host.ApplyNativeSettings();
        updateLabels();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    static INT_PTR CALLBACK dialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        auto *s = reinterpret_cast<SettingsWindow *>(GetWindowLongPtrW(hwnd, DWLP_USER));
        if (msg == WM_INITDIALOG)
        {
            s = reinterpret_cast<SettingsWindow *>(lp);
            SetWindowLongPtrW(hwnd, DWLP_USER, lp);
            s->window = hwnd;
            SetWindowTextW(hwnd, L"TaskBarPlusPlus 设置");
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(theApp.GetMenuIcon(IDI_SETTINGS)));
            s->updateStyle();
            for (int i = 0; i < static_cast<int>(std::size(pages)); ++i)
                s->createButton(Nav + i, pages[i].name);
            for (const auto &section : pages)
                for (auto &e : section.controls)
                    s->createButton(e.id, e.name);
            s->fitWindow();
            s->showPage(s->page);
            return FALSE;
        }
        if (!s)
            return FALSE;
        switch (msg)
        {
        case WM_CLOSE:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            theApp.SetSensorInspector(false);
            return TRUE;
        case WM_COMMAND:
            if (HIWORD(wp) == BN_CLICKED)
            {
                s->act(LOWORD(wp));
                return TRUE;
            }
            break;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            s->updateStyle();
            s->layout();
            return TRUE;
        case WM_DPICHANGED:
            s->updateStyle();
            s->fitWindow(reinterpret_cast<RECT *>(lp));
            return TRUE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_TIMER:
            if (wp == 1 && s->page == 1)
            {
                s->updateGpuLabel();
                RECT readings{s->left, s->px(72) + 4 * s->rowH, s->width, s->height};
                InvalidateRect(hwnd, &readings, FALSE);
            }
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (s->width && s->height)
                s->paint(dc);
            EndPaint(hwnd, &ps);
            return TRUE;
        }
        case WM_PRINTCLIENT:
            s->paint(reinterpret_cast<HDC>(wp));
            return TRUE;
        case WM_DRAWITEM:
            if (lp && wp)
            {
                s->drawControl(*reinterpret_cast<DRAWITEMSTRUCT *>(lp));
                return TRUE;
            }
            break;
        }
        return FALSE;
    }

  public:
    SettingsWindow(CTrafficMonitorDlg &owner, int initial) : host(owner), page(initial) {}
    ~SettingsWindow() { freeFonts(); }
    int run()
    {
        struct alignas(DWORD) Layout
        {
            DLGTEMPLATE dialog;
            WORD menu, windowClass, title;
        } definition{};
        definition.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | WS_CLIPCHILDREN;
        definition.dialog.cx = 410;
        definition.dialog.cy = 290;
        return static_cast<int>(DialogBoxIndirectParamW(AfxGetInstanceHandle(), &definition.dialog, host.GetSafeHwnd(),
                                                        dialogProc, reinterpret_cast<LPARAM>(this)));
    }
};
} // namespace

void CTrafficMonitorDlg::ShowNativeSettings(int page)
{
    static bool open = false;
    if (open || m_closing)
        return;
    CFlagLocker guard(open);
    theApp.RememberPromptTarget();
    const int next = SettingsWindow(*this, page).run();
    switch (next)
    {
    case Items:
    case Readings:
        OnDisplaySettings();
        break;
    case FontStyle:
        OpenAdvancedOptions(1);
        break;
    case Classic:
        OpenAdvancedOptions(2);
        break;
    case Network:
        OnNetworkInfo();
        break;
    case History:
        OnTrafficHistory();
        break;
    case Plugins:
        OnPluginManage();
        break;
    case About:
        OnAppAbout();
        break;
    case -1:
        OpenAdvancedOptions(1);
        break;
    default:
        break;
    }
}

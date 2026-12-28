// Native prompt flyout. The library process lives only as long as its window.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <imm.h>
#include <algorithm>
#include <vector>
#include "LibrarySession.h"
#include "PanelActions.h"
#include "PanelDrawing.h"
#include "MarkdownPreview.h"
#include "Template.h"
#include "TextUtil.h"
#include "resource.h"

namespace tbpp
{
namespace
{

constexpr wchar_t kAppTitle[] = L"提示词库";
constexpr int kDefaultWidth = 456;
constexpr int kDefaultHeight = 572;
constexpr int kMinWidth = 374;
constexpr int kMinHeight = 412;
constexpr int kRowHeight = 76;
constexpr UINT kDismiss = WM_APP + 15;
enum Timer : UINT_PTR
{
    Autosave = 1,
    Checkpoint,
    Notify,
    Search,
    UseAfterAlt
};

struct Command
{
    int id;
    const wchar_t *text;
    const wchar_t *icon;
    const wchar_t *tooltip;
};

const Command controls[] = {{IDC_NEW, L"新建", L"\xe710", L"新建提示词  Ctrl+N"},
                            {IDC_PIN_PANEL, L"固定", L"\xe718", L"固定窗口  Ctrl+P"},
                            {IDC_MORE, L"更多", L"\xe712", L"更多操作与数据管理"},
                            {IDC_CLOSE_PANEL, L"关闭", L"\xe8bb", L"关闭窗口"},
                            {IDC_CLEAR_SEARCH, L"清除", L"\xe894", L"清除搜索"},
                            {IDC_ALL, L"全部", L"", nullptr},
                            {IDC_STARRED, L"收藏", L"", nullptr},
                            {IDC_CATEGORIES, L"分类", L"\xe70d", nullptr},
                            {IDC_TAG_FILTER, L"标签", L"\xe70d", nullptr},
                            {IDC_NEW_EMPTY, L"新建提示词", L"\xe710", nullptr},
                            {IDC_EDIT_PROMPT, L"编辑", L"\xe70f", L"编辑  Ctrl+E"},
                            {IDC_QUICK_FAV, L"收藏", L"\xe734", L"切换收藏  Ctrl+D"},
                            {IDC_QUICK_COPY, L"复制", L"\xe8c8", L"复制内容  Ctrl+Enter"},
                            {IDC_QUICK_PASTE, L"粘贴", L"\xe77f", L"粘贴到原窗口  Enter"},
                            {IDC_BACK, L"返回", L"\xe72b", L"返回列表  Esc"},
                            {IDC_FAV, L"收藏", L"\xe734", L"切换收藏  Ctrl+D"},
                            {IDC_TAB_EDIT, L"编辑", L"", nullptr},
                            {IDC_TAB_PREVIEW, L"预览", L"", nullptr},
                            {IDC_VARS, L"插入变量", L"\xe70d", nullptr},
                            {IDC_SAVE, L"保存", L"", L"保存  Ctrl+S"},
                            {IDC_DELETE, L"删除", L"\xe74d", L"删除此提示词"},
                            {IDC_COPY, L"复制", L"\xe8c8", L"复制内容"},
                            {IDC_PASTE, L"粘贴", L"\xe77f", L"粘贴到原窗口"}};

const Command *button(int id)
{
    for (auto &c : controls)
        if (c.id == id)
            return &c;
    return nullptr;
}

RECT workArea(POINT point)
{
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &mi))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    return mi.rcWork;
}

int dpiAt(POINT point, int fallback)
{
    UINT x{}, y{};
    return SUCCEEDED(GetDpiForMonitor(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST),
                                      MDT_EFFECTIVE_DPI, &x, &y)) && x ? static_cast<int>(x) : fallback;
}

POINT activationPoint(const Destination &target)
{
    GUITHREADINFO ti{sizeof(ti)};
    if (target.valid() && GetGUIThreadInfo(target.thread, &ti) && ti.hwndCaret &&
        GetAncestor(ti.hwndCaret, GA_ROOT) == target.window)
    {
        POINT caret{ti.rcCaret.left, ti.rcCaret.bottom};
        if (ClientToScreen(ti.hwndCaret, &caret))
            return caret;
    }
    POINT p{};
    GetCursorPos(&p);
    return p;
}

RECT placePanel(POINT anchor, int width, int height, int margin)
{
    RECT work = workArea(anchor);
    if (work.right <= work.left + 2 * margin || work.bottom <= work.top + 2 * margin)
        return {work.left, work.top, work.left + width, work.top + height};
    width = std::min<int>(width, work.right - work.left - 2 * margin);
    height = std::min<int>(height, work.bottom - work.top - 2 * margin);
    int x = std::clamp<int>(anchor.x - 2 * margin, work.left + margin, work.right - width - margin);
    int y = anchor.y + margin;
    if (y + height + margin > work.bottom)
        y = anchor.y - height - margin;
    y = std::clamp<int>(y, work.top + margin, work.bottom - height - margin);
    return {x, y, x + width, y + height};
}

std::wstring menuLabel(const std::wstring &s)
{
    std::wstring result;
    for (auto ch : s)
    {
        if (ch == L'&')
            result += L'&';
        result += ch;
    }
    return result;
}

class Panel
{
    HWND wnd{};
    HWND controller{};
    HWND tips{};
    HINSTANCE instance;
    PanelStyle style;
    PromptStore store;
    std::wstring path;
    std::wstring key;
    Destination destination;
    std::vector<Prompt> results;
    PromptQuery filter;
    Prompt active;
    std::wstring selection;
    std::wstring feedback;
    std::wstring saveState;
    int index = -1;
    int64_t pendingUse{};
    ULONGLONG releaseDeadline{};
    int hovered = 0;
    int hotRow = -1;
    int width = 0, height = 0;
    bool editing = false, preview = false, pinned = false;
    bool suppress = false, dirty = false, savingError = false;
    bool checkpointPending = false, needsRecovery = false;
    bool ready = false, closing = false, modal = false, pasting = false;
    bool ime = false, armed = false;
    bool resized = false, placing = false;
    int launchFocus = 0;
    POINT anchor{};
    RECT searchBox{}, titleBox{}, categoryBox{}, tagsBox{}, bodyBox{}, listBox{};
    int px(int size) const { return style.px(size); }
    HWND get(int id) const { return GetDlgItem(wnd, id); }
    bool selected() const { return index >= 0 && index < static_cast<int>(results.size()); }
    bool favorite() const { return editing ? active.favorite : (selected() && results[index].favorite); }

    void say(const std::wstring &message, bool error = false)
    {
        bool sizeChanged = !editing && message.empty() != feedback.empty();
        feedback = message;
        savingError = error;
        KillTimer(wnd, Notify);
        if (!message.empty() && !error)
            SetTimer(wnd, Notify, 2800, nullptr);
        if (sizeChanged)
            layout();
        InvalidateRect(wnd, nullptr, FALSE);
    }

    void error(const std::wstring &message)
    {
        modal = true;
        MessageBoxW(wnd, message.c_str(), kAppTitle, MB_OK | MB_ICONERROR);
        modal = false;
    }

    HWND add(const wchar_t *name, int id, DWORD flags, const wchar_t *text = L"")
    {
        HWND child = CreateWindowExW(0, name, text, flags | WS_TABSTOP | WS_CHILD, 0, 0, 1, 1, wnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        if (child)
            SetWindowSubclass(child, childProc, id, reinterpret_cast<DWORD_PTR>(this));
        return child;
    }

    bool addButton(const Command &command)
    {
        HWND child = add(L"BUTTON", command.id, BS_OWNERDRAW, command.text);
        if (!child)
            return false;
        if (tips && command.tooltip)
        {
            TOOLINFOW info{sizeof(info)};
            info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            info.hwnd = wnd;
            info.uId = reinterpret_cast<UINT_PTR>(child);
            info.lpszText = const_cast<wchar_t *>(command.tooltip);
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        }
        return true;
    }

    bool addEdit(int id, const wchar_t *cue, int limit)
    {
        DWORD flags = id == IDC_EDITOR ? ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | ES_NOHIDESEL | WS_VSCROLL
                                       : ES_AUTOHSCROLL;
        HWND edit = add(L"EDIT", id, flags);
        if (!edit)
            return false;
        SendMessageW(edit, EM_SETLIMITTEXT, limit, 0);
        SetPropW(edit, L"TBPP.Placeholder", const_cast<wchar_t *>(cue));
        return true;
    }

    bool createChildren()
    {
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0,
                               0, 0, wnd, nullptr, instance, nullptr);
        if (!addEdit(IDC_SEARCH, L"搜索标题、正文、分类或标签", 512))
            return false;
        for (auto &cmd : controls)
        {
            if (cmd.id == IDC_EDIT_PROMPT)
            {
                if (!add(L"LISTBOX", IDC_LIST,
                         LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL |
                             WS_CLIPCHILDREN))
                    return false;
            }
            if (cmd.id == IDC_FAV)
            {
                if (!addEdit(IDC_TITLE, L"标题（可选）", 200) || !addEdit(IDC_CATEGORY, L"分类", 60) ||
                    !addEdit(IDC_TAGS, L"标签，用逗号分隔", 2048))
                    return false;
            }
            if (cmd.id == IDC_SAVE && !addEdit(IDC_EDITOR, L"", 1000000))
                return false;
            if (!addButton(cmd))
                return false;
        }
        return true;
    }

    void refreshStyle()
    {
        style.load(GetDpiForWindow(wnd));
        const auto &c = style.color;
        applyTitleBarTheme(wnd, c.dark);
        DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
        DwmSetWindowAttribute(wnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
        DWM_SYSTEMBACKDROP_TYPE material =
            c.highContrast ? DWMSBT_NONE : (editing || pinned ? DWMSBT_MAINWINDOW : DWMSBT_TRANSIENTWINDOW);
        DwmSetWindowAttribute(wnd, DWMWA_SYSTEMBACKDROP_TYPE, &material, sizeof(material));
        for (HWND h = GetWindow(wnd, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
        {
            int id = GetDlgCtrlID(h);
            HFONT font = (id == IDC_TITLE || id == IDC_SAVE) ? style.strong : style.body;
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            if (!button(id))
                SetWindowTheme(h, c.highContrast ? nullptr : (c.dark ? L"DarkMode_Explorer" : L"Explorer"), nullptr);
            if (auto cue = GetPropW(h, L"TBPP.Placeholder"))
                SendMessageW(h, EM_SETCUEBANNER, TRUE,
                             c.dark ? reinterpret_cast<LPARAM>(L"") : reinterpret_cast<LPARAM>(cue));
        }
        SendMessageW(get(IDC_LIST), LB_SETITEMHEIGHT, 0, px(kRowHeight));
        layout();
        if (preview)
            renderPreview();
    }

    void arrange(int id, int x, int y, int w, int h, bool visible)
    {
        auto control = get(id);
        if (!control)
            return;
        if (!visible)
        {
            ShowWindow(control, SW_HIDE);
            return;
        }
        SetWindowPos(control, nullptr, x, y, std::max(1, w), std::max(1, h),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    }

    void layout()
    {
        if (!get(IDC_LIST) || !style.body)
            return;
        RECT client{};
        GetClientRect(wnd, &client);
        width = client.right;
        height = client.bottom;
        const int w = width, h = height;
        const int margin = px(16);
        const int end = w - margin;
        const int contentWidth = w - margin * 2;
        const bool available = !results.empty();
        const int floorY = h - px(54);
        const int actionY = h - px(43);
        const bool browse = !editing;
        const bool searching = GetWindowTextLengthW(get(IDC_SEARCH)) != 0;
        arrange(IDC_CLOSE_PANEL, w - px(43), px(8), px(34), px(32), true);
        arrange(IDC_MORE, w - px(79), px(8), px(34), px(32), true);
        arrange(IDC_PIN_PANEL, w - px(115), px(8), px(34), px(32), true);
        arrange(IDC_NEW, w - px(201), px(9), px(78), px(30), browse);
        arrange(IDC_BACK, px(9), px(8), px(34), px(32), editing);
        arrange(IDC_FAV, w - px(151), px(8), px(34), px(32), editing);

        searchBox = {margin, px(52), end, px(89)};
        arrange(IDC_SEARCH, margin + px(36), px(60), contentWidth - px(searching ? 75 : 48), px(22), browse);
        arrange(IDC_CLEAR_SEARCH, end - px(32), px(56), px(28), px(27), browse && searching);
        arrange(IDC_ALL, margin, px(96), px(50), px(32), browse);
        arrange(IDC_STARRED, margin + px(54), px(96), px(50), px(32), browse);
        const int menuWidth = std::min(px(filter.filterValue.empty() ? 78 : 125), (contentWidth - px(112)) / 2);
        arrange(IDC_CATEGORIES, end - 2 * menuWidth - px(4), px(96), menuWidth, px(32), browse);
        arrange(IDC_TAG_FILTER, end - menuWidth, px(96), menuWidth, px(32), browse);
        listBox = {px(8), px(134), w - px(8), floorY - px(feedback.empty() ? 4 : 43)};
        arrange(IDC_LIST, listBox.left, listBox.top, listBox.right - listBox.left, listBox.bottom - listBox.top,
                browse && available);
        arrange(IDC_NEW_EMPTY, (w - px(140)) / 2, (listBox.top + listBox.bottom) / 2 + px(32), px(140), px(34),
                browse && !available);
        arrange(IDC_QUICK_FAV, px(12), actionY, px(34), px(32), browse && available);
        arrange(IDC_EDIT_PROMPT, px(50), actionY, px(70), px(32), browse && available);
        arrange(IDC_QUICK_COPY, end - px(177), actionY, px(79), px(32), browse && available);
        arrange(IDC_QUICK_PASTE, end - px(90), actionY, px(90), px(32), browse && available);
        EnableWindow(get(IDC_QUICK_PASTE), destination.valid() && destination.focus);

        titleBox = {margin, px(52), end, px(89)};
        int divider = margin + contentWidth * 2 / 5;
        categoryBox = {margin, px(98), divider - px(4), px(133)};
        tagsBox = {divider + px(4), px(98), end, px(133)};
        auto field = [&](int id, const RECT &box) {
            arrange(id, box.left + px(11), box.top + px(7), box.right - box.left - px(22), px(21), editing);
        };
        field(IDC_TITLE, titleBox);
        field(IDC_CATEGORY, categoryBox);
        field(IDC_TAGS, tagsBox);
        arrange(IDC_TAB_EDIT, margin, px(140), px(50), px(32), editing);
        arrange(IDC_TAB_PREVIEW, margin + px(54), px(140), px(50), px(32), editing);
        arrange(IDC_VARS, end - px(106), px(140), px(106), px(32), editing && !preview);
        bodyBox = {margin, px(178), end, floorY - px(30)};
        for (int id : {IDC_EDITOR, IDC_PREVIEW})
        {
            arrange(id, margin + px(11), bodyBox.top + px(10), contentWidth - px(17),
                    bodyBox.bottom - bodyBox.top - px(20), editing && preview == (id == IDC_PREVIEW));
        }
        arrange(IDC_DELETE, px(12), actionY, px(34), px(32), editing);
        arrange(IDC_COPY, end - px(252), actionY, px(76), px(32), editing);
        arrange(IDC_PASTE, end - px(168), actionY, px(76), px(32), editing);
        arrange(IDC_SAVE, end - px(84), actionY, px(84), px(32), editing);
        EnableWindow(get(IDC_DELETE), active.id != 0);
        EnableWindow(get(IDC_PASTE), destination.valid() && destination.focus);
        RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    void paint(HDC output)
    {
        RECT bounds{0, 0, width, height};
        PaintBuffer buffer(output, bounds);
        HDC dc = buffer.dc();
        const auto &c = style.color;
        fill(dc, bounds, c.bg);
        auto text = [&](HFONT font, COLORREF color, const std::wstring &value, RECT r, UINT align = DT_LEFT) {
            label(dc, font, color, value, r, align);
        };
        const int m = px(16), w = width, h = height;
        fill(dc, {0, h - px(54), w, h}, c.statusBg);
        fill(dc, {0, h - px(54), w, h - px(54) + 1}, c.border);
        auto input = [&](RECT r, int id) {
            auto focused = GetFocus() == get(id);
            surface(dc, r, px(5), c.inputBg, c.border);
            COLORREF line = focused ? c.accent : mixColor(c.border, c.text, .32);
            int thick = focused ? px(2) : 1;
            fill(dc, {r.left + px(3), r.bottom - thick, r.right - px(3), r.bottom}, line);
        };
        if (!editing)
        {
            text(style.caption, c.text, kAppTitle, {m + px(2), 0, w - px(205), px(48)});
            input(searchBox, IDC_SEARCH);
            text(style.glyph, c.subText, L"\xe721", {m, searchBox.top, m + px(38), searchBox.bottom}, DT_CENTER);
            if (results.empty())
            {
                int center = (listBox.top + listBox.bottom) / 2;
                bool filtered = filter.filter != PromptFilterKind::All || !filter.search.empty();
                text(style.largeGlyph, c.subText, filtered ? L"\xe721" : L"\xf0e3",
                     {m, center - px(66), w - m, center - px(18)}, DT_CENTER);
                text(style.strong, c.text, filtered ? L"没有匹配的提示词" : L"还没有提示词",
                     {m, center - px(13), w - m, center + px(15)}, DT_CENTER);
                text(style.detailFont, c.subText, L"Ctrl+N  新建     ·     Ctrl+O  导入", {m, h - px(53), w - m, h},
                     DT_CENTER);
            }
            if (!feedback.empty())
            {
                RECT notice{m, h - px(91), w - m, h - px(60)};
                surface(dc, notice, px(6), c.panel, c.border);
                text(style.detailFont, savingError ? c.danger : c.text, feedback, notice, DT_CENTER);
            }
        }
        else
        {
            text(style.caption, c.text, needsRecovery ? L"恢复草稿" : (active.id ? L"编辑提示词" : L"新建提示词"),
                 {px(50), 0, w - px(154), px(48)});
            input(titleBox, IDC_TITLE);
            input(categoryBox, IDC_CATEGORY);
            input(tagsBox, IDC_TAGS);
            input(bodyBox, preview ? IDC_PREVIEW : IDC_EDITOR);
            std::wstring state = feedback.empty() ? saveState : feedback;
            text(style.detailFont, savingError ? c.danger : c.subText, state,
                 {m + px(2), bodyBox.bottom, w - px(104), h - px(55)});
            text(style.detailFont, c.subText, std::to_wstring(GetWindowTextLengthW(get(IDC_EDITOR))) + L" 字",
                 {w - px(100), bodyBox.bottom, w - m, h - px(55)}, DT_RIGHT);
        }
    }

    void drawButton(const DRAWITEMSTRUCT &dis)
    {
        auto cmd = button(dis.CtlID);
        if (!cmd)
            return;
        auto &c = style.color;
        const int id = cmd->id;
        RECT r = dis.rcItem;
        PaintBuffer buffer(dis.hDC, r);
        HDC dc = buffer.dc();
        const int w = r.right, h = r.bottom;
        bool disabled = dis.itemState & ODS_DISABLED;
        bool down = dis.itemState & ODS_SELECTED;
        bool hot = hovered == id && !disabled;
        bool action = id == IDC_QUICK_PASTE || id == IDC_QUICK_COPY || id == IDC_QUICK_FAV || id == IDC_EDIT_PROMPT ||
                      id == IDC_COPY || id == IDC_DELETE || id == IDC_SAVE || id == IDC_PASTE;
        bool primary = id == IDC_NEW || id == IDC_SAVE || id == IDC_NEW_EMPTY || id == IDC_QUICK_PASTE ||
                       (id == IDC_QUICK_COPY && !IsWindowEnabled(get(IDC_QUICK_PASTE)));
        bool bordered = id == IDC_QUICK_COPY || id == IDC_COPY || id == IDC_PASTE;
        bool chosen = (id == IDC_ALL && filter.filter == PromptFilterKind::All) ||
                      (id == IDC_STARRED && filter.filter == PromptFilterKind::Favorites) ||
                      (id == IDC_CATEGORIES && filter.filter == PromptFilterKind::Category) ||
                      (id == IDC_TAG_FILTER && filter.filter == PromptFilterKind::Tag) ||
                      (id == IDC_TAB_EDIT && !preview) || (id == IDC_TAB_PREVIEW && preview);
        bool drop = id == IDC_CATEGORIES || id == IDC_TAG_FILTER || id == IDC_VARS;
        bool iconOnly = id == IDC_PIN_PANEL || id == IDC_CLOSE_PANEL || id == IDC_MORE || id == IDC_FAV ||
                        id == IDC_QUICK_FAV || id == IDC_BACK || id == IDC_DELETE || id == IDC_CLEAR_SEARCH;
        auto background = action ? c.statusBg : (id == IDC_CLEAR_SEARCH ? c.inputBg : c.bg);
        fill(dc, r, background);
        COLORREF fg = c.text;
        if (disabled)
        {
            fg = c.highContrast ? GetSysColor(COLOR_GRAYTEXT) : mixColor(background, c.text, .35);
            if (primary || bordered)
                surface(dc, r, px(5), background, c.border);
        }
        else if (primary)
        {
            auto base = mixColor(c.accent, background, down ? .2 : (hot ? .09 : 0.0));
            surface(dc, r, px(5), base, base);
            fg = c.onAccent;
        }
        else if (down || hot || (id == IDC_PIN_PANEL && pinned))
        {
            auto base = down ? c.border : c.hover;
            if (id == IDC_CLOSE_PANEL && !c.highContrast)
                base = RGB(196, 43, 28);
            surface(dc, r, px(5), base, base);
            if (id == IDC_CLOSE_PANEL || c.highContrast)
                fg = c.highContrast ? c.onAccent : RGB(255, 255, 255);
            else if (id == IDC_DELETE)
                fg = c.danger;
        }
        else if (bordered)
        {
            surface(dc, r, px(5), c.panel, c.border);
        }
        if (chosen)
        {
            int n = px(9);
            surface(dc, {n, h - px(3), w - n, h}, px(1), c.accent, c.accent);
        }
        std::wstring title = controlText(dis.hwndItem);
        std::wstring glyph = cmd->icon;
        if (id == IDC_PIN_PANEL && pinned)
        {
            glyph = L"\xe77a";
            fg = c.accent;
        }
        if ((id == IDC_FAV || id == IDC_QUICK_FAV) && favorite())
        {
            glyph = L"\xe735";
            fg = c.accent;
        }
        if (iconOnly)
        {
            label(dc, style.glyph, fg, glyph, r, DT_CENTER);
        }
        else if (drop)
        {
            if (chosen)
                title = filter.filterValue.empty() ? L"未分类" : filter.filterValue;
            label(dc, style.body, fg, title, {px(6), 0, w - px(25), h}, DT_RIGHT);
            label(dc, style.smallGlyph, fg, glyph, {w - px(21), 0, w - px(5), h}, DT_CENTER);
        }
        else
        {
            if (!glyph.empty())
            {
                const int left = std::max(0, (w - px(22 + 14 * static_cast<int>(title.size()))) / 2);
                label(dc, style.glyph, fg, glyph, {left, 0, left + px(18), h}, DT_CENTER);
                r.left = left + px(23);
            }
            label(dc, (chosen || primary) ? style.strong : style.body, fg, title, r,
                  glyph.empty() ? DT_CENTER : DT_LEFT);
        }
        if ((dis.itemState & ODS_FOCUS) && !(dis.itemState & ODS_NOFOCUSRECT))
        {
            RECT focus = dis.rcItem;
            InflateRect(&focus, -px(3), -px(3));
            DrawFocusRect(dc, &focus);
        }
    }

    void drawItem(const DRAWITEMSTRUCT &dis)
    {
        if (dis.CtlID != IDC_LIST)
        {
            drawButton(dis);
            return;
        }
        if (dis.itemID >= results.size())
            return;
        PaintBuffer buffer(dis.hDC, dis.rcItem);
        HDC dc = buffer.dc();
        RECT r = dis.rcItem;
        const auto &c = style.color;
        const Prompt &p = results[dis.itemID];
        const bool chosen = (dis.itemState & ODS_SELECTED) != 0;
        const bool hot = hotRow == static_cast<int>(dis.itemID);
        fill(dc, r, c.bg);
        InflateRect(&r, -px(6), -px(2));
        auto bg = chosen ? c.selBg : (hot ? c.hover : c.panel);
        auto fg = (chosen || hot) && c.highContrast ? c.onAccent : c.text;
        auto muted = (chosen || hot) && c.highContrast ? fg : c.subText;
        surface(dc, r, px(6), bg, c.highContrast ? fg : mixColor(bg, c.border, .7));
        if (chosen)
        {
            int mid = (r.top + r.bottom) / 2;
            RECT line{r.left, mid - px(12), r.left + px(3), mid + px(12)};
            surface(dc, line, px(2), c.accent, c.accent);
        }
        int x = r.left + px(14), end = r.right - px(14);
        int y = r.top + px(6);
        label(dc, style.strong, fg, p.title, {x, y, end - px(28), y + px(21)});
        if (p.favorite || chosen || hot)
            label(dc, style.glyph, p.favorite && !c.highContrast ? c.accent : muted, p.favorite ? L"\xe735" : L"\xe734",
                  {end - px(19), y, end, y + px(21)}, DT_CENTER);
        const auto previewLine = replaceNewlinesForPreview(p.content);
        label(dc, style.body, muted, previewLine, {x, y + px(21), end, y + px(41)});
        std::wstring meta = p.category;
        for (size_t i = 0; i < std::min<size_t>(p.tags.size(), 3); ++i)
        {
            if (!meta.empty())
                meta += L"    ";
            meta += L"#" + p.tags[i];
        }
        if (meta.empty())
            meta = formatLocalTime(p.updatedAt, L"%Y/%m/%d");
        label(dc, style.detailFont, muted, meta, {x, y + px(42), end - px(74), y + px(60)});
        std::wstring hint = chosen ? (IsWindowEnabled(get(IDC_QUICK_PASTE)) ? L"Enter 粘贴" : L"Enter 复制")
                                   : formatLocalTime(p.updatedAt, L"%H:%M");
        label(dc, style.detailFont, chosen && !c.highContrast ? c.accent : muted, hint,
              {end - px(76), y + px(42), end, y + px(60)}, DT_RIGHT);
    }

    void changeIndex(int next)
    {
        index = results.empty() ? -1 : std::clamp(next, 0, static_cast<int>(results.size()) - 1);
        SendMessageW(get(IDC_LIST), LB_SETCURSEL, index, 0);
        InvalidateRect(get(IDC_QUICK_FAV), nullptr, FALSE);
    }

    void fitInitialContent(bool reanchor = false)
    {
        // Keep the popup near the caret. Typing a filter must not move the
        // results underneath the pointer, so resize only on view transitions.
        if ((resized && !reanchor) || pinned || IsZoomed(wnd))
            return;
        int rows = std::clamp<int>(static_cast<int>(results.size()), 2, 5);
        int desired = editing ? kDefaultHeight : (results.empty() ? kMinHeight : 192 + rows * kRowHeight);
        const int dpi = dpiAt(anchor, style.dpi);
        const int w = resized ? MulDiv(width, dpi, style.dpi) : MulDiv(kDefaultWidth, dpi, 96);
        const int h = resized ? MulDiv(height, dpi, style.dpi) : MulDiv(std::max(kMinHeight, desired), dpi, 96);
        const auto r = placePanel(anchor, w, h, MulDiv(10, dpi, 96));
        // A forwarded launch may cross monitors. Do not apply a second,
        // suggested WM_DPICHANGED rectangle on top of our target-DPI one.
        placing = true;
        SetWindowPos(wnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        placing = false;
        if (ready && static_cast<int>(GetDpiForWindow(wnd)) != style.dpi)
            refreshStyle();
    }

    void focusField(int id)
    {
        if (IsWindowVisible(wnd))
            SetFocus(get(id));
        else
            launchFocus = id;
    }

    void refreshList(int64_t preserve = 0)
    {
        KillTimer(wnd, Search);
        filter.search = controlText(get(IDC_SEARCH));
        filter.previewOnly = true;
        std::wstring problem;
        std::vector<Prompt> rows;
        if (!store.listPrompts(filter, rows, &problem))
        {
            say(L"无法读取列表。" + problem, true);
            return;
        }
        results = std::move(rows);
        int next = 0;
        auto list = get(IDC_LIST);
        // WM_SETREDRAW on a hidden child can make it visible again on re-enable.
        bool visible = IsWindowVisible(list) != FALSE;
        if (visible)
            SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (int i = 0; i < static_cast<int>(results.size()); ++i)
        {
            if (results[i].id == preserve)
                next = i;
            auto added = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(results[i].title.c_str()));
            if (added < 0)
            {
                results.resize(i);
                say(L"列表无法完整显示，请缩小搜索范围。", true);
                break;
            }
        }
        hotRow = -1;
        changeIndex(next);
        if (visible)
            SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        layout();
        if (selected())
            SendMessageW(list, LB_SETTOPINDEX, std::max(0, index - 2), 0);
    }

    bool readSelected(Prompt &p)
    {
        if (!selected())
            return false;
        std::wstring problem;
        if (store.getPrompt(results[index].id, p, &problem))
            return true;
        say(problem, true);
        refreshList();
        return false;
    }

    void stopSaving()
    {
        KillTimer(wnd, Autosave);
        KillTimer(wnd, Checkpoint);
        checkpointPending = false;
    }

    Draft currentDraft() const
    {
        Draft draft;
        draft.prompt = active;
        draft.prompt.content = controlText(get(IDC_EDITOR));
        draft.prompt.title = controlText(get(IDC_TITLE));
        draft.prompt.category = controlText(get(IDC_CATEGORY));
        draft.tagText = controlText(get(IDC_TAGS));
        return draft;
    }

    bool writeDraft()
    {
        if (!dirty || !editing)
            return true;
        if (checkpointDraft(path, currentDraft()))
            return true;
        say(L"草稿写入失败，请检查可用空间和写入权限。", true);
        return false;
    }

    void changed()
    {
        if (suppress || !editing)
            return;
        dirty = true;
        feedback.clear();
        savingError = false;
        saveState = L"正在编辑";
        // Never move this deadline on another keystroke. Autosave is debounced,
        // but even uninterrupted input gets a durable checkpoint every second.
        if (!checkpointPending)
        {
            checkpointPending = SetTimer(wnd, Checkpoint, 1000, nullptr) != 0;
            if (!checkpointPending)
                writeDraft();
        }
        SetTimer(wnd, Autosave, 1200, nullptr);
        InvalidateRect(wnd, nullptr, FALSE);
    }

    bool save(bool automatic)
    {
        if (!editing)
            return true;
        stopSaving();
        Draft draft = currentDraft();
        if (trimWs(draft.prompt.content).empty())
        {
            if (dirty)
                writeDraft();
            say(L"请填写提示词正文。", true);
            return false;
        }
        if (!dirty && active.id)
            return true;
        auto &p = draft.prompt;
        std::wstring problem;
        if (p.id)
        {
            Prompt latest;
            if (!store.getPrompt(p.id, latest, &problem) || latest.updatedAt != p.updatedAt ||
                latest.createdAt != p.createdAt || latest.content != active.content)
            {
                writeDraft();
                say(L"原记录已更改。请将当前内容另存为新提示词。", true);
                if (automatic)
                    return false;
                // TaskDialog runs a nested message loop. Keep a second
                // instance from switching views underneath this draft.
                modal = true;
                const int choice = showChoices(wnd, L"原提示词已更改",
                                               L"保留外部更改，将当前内容保存为新提示词。", L"另存为新提示词");
                modal = false;
                if (choice != 101)
                    return false;
                p.id = 0;
            }
        }
        p.tags = splitTags(draft.tagText);
        if (p.sourceApp.empty())
            p.sourceApp = L"PromptLibrary";
        if (!(p.id ? store.updatePrompt(p, &problem) : store.addPrompt(p, &problem)))
        {
            writeDraft();
            say(L"保存失败。" + problem, true);
            return false;
        }
        active = std::move(p);
        dirty = false;
        needsRecovery = false;
        if (GetFocus() != get(IDC_TITLE) && trimWs(controlText(get(IDC_TITLE))).empty())
        {
            suppress = true;
            SetWindowTextW(get(IDC_TITLE), active.title.c_str());
            suppress = false;
        }
        saveState = L"已保存 " + formatLocalTime(nowUnixMs(), L"%H:%M:%S");
        say(L"");
        if (!clearDraft(path))
            say(L"内容已保存，旧草稿暂时无法清除。", true);
        EnableWindow(get(IDC_DELETE), TRUE);
        InvalidateRect(wnd, nullptr, FALSE);
        return true;
    }

    bool leave()
    {
        if (!editing || !dirty)
            return true;
        if (save(true))
            return true;
        modal = true;
        int choice = showChoices(wnd, L"有未保存的更改", feedback, L"保留草稿并退出编辑", L"放弃本次编辑");
        modal = false;
        if (choice == 101)
        {
            if (!writeDraft())
                return false;
            // Avoid letting a new draft replace this one. Close the editor process
            // so recovery runs before this library accepts another edit.
            stopSaving();
            dirty = false;
            closing = true;
            DestroyWindow(wnd);
            return false;
        }
        if (choice != 102 || !clearDraft(path))
            return false;
        dirty = false;
        stopSaving();
        return true;
    }

    void close()
    {
        if (closing || modal || !leave())
            return;
        closing = true;
        DestroyWindow(wnd);
    }

    void back()
    {
        if (!leave())
            return;
        stopSaving();
        const int64_t id = active.id;
        active = {};
        editing = preview = false;
        say(L"");
        refreshList(id);
        fitInitialContent();
        SetFocus(get(IDC_SEARCH));
        SendMessageW(get(IDC_SEARCH), EM_SETSEL, 0, -1);
    }

    void startEditor(Prompt p, const Draft *recovery = nullptr)
    {
        stopSaving();
        say(L"");
        saveState = L"";
        preview = false;
        editing = true;
        active = std::move(p);
        suppress = true;
        SetWindowTextW(get(IDC_TITLE), active.title.c_str());
        SetWindowTextW(get(IDC_CATEGORY), active.category.c_str());
        SetWindowTextW(get(IDC_TAGS), recovery ? recovery->tagText.c_str() : joinTags(active.tags).c_str());
        SetWindowTextW(get(IDC_EDITOR), active.content.c_str());
        SendMessageW(get(IDC_EDITOR), EM_SETSEL, 0, 0);
        suppress = false;
        dirty = needsRecovery = recovery != nullptr;
        if (recovery)
            saveState = L"已恢复草稿，保存为新提示词";
        else if (active.id)
            saveState = L"已保存";
        else
            saveState = L"支持 Markdown";
        fitInitialContent();
        refreshStyle();
        focusField(active.id ? IDC_EDITOR : IDC_TITLE);
    }

    void editSelection()
    {
        Prompt p;
        if (readSelected(p))
            startEditor(std::move(p));
    }

    void captureDraft(const CaptureResult &capture)
    {
        Prompt p;
        p.content = capture.text;
        p.sourceApp = capture.sourceApp;
        selection = capture.text;
        startEditor(std::move(p));
        if (capture.truncated)
        {
            say(L"选区超过 100 万字符，请分段保存。", true);
        }
        else if (trimWs(active.content).empty())
        {
            say(L"未取得选区，请直接输入或粘贴正文。", true);
            focusField(IDC_EDITOR);
        }
        else
        {
            changed();
            writeDraft();
            if (!savingError)
                saveState = L"已读取选区，等待自动保存";
        }
    }

    void toggleFavorite()
    {
        if (editing)
        {
            active.favorite = !active.favorite;
            changed();
            InvalidateRect(get(IDC_FAV), nullptr, FALSE);
        }
        else if (selected())
        {
            const auto id = results[index].id;
            std::wstring err;
            if (store.setFavorite(id, !results[index].favorite, &err))
                refreshList(id);
            else
                say(err, true);
        }
    }

    void remove()
    {
        if (editing && !active.id)
            return;
        if (editing && dirty && !save(false))
            return;
        Prompt p;
        if (editing)
            p = active;
        else if (!readSelected(p))
            return;
        modal = true;
        int choice = showChoices(wnd, L"删除此提示词？", p.title + L"\n\n删除后无法撤销。", L"删除");
        modal = false;
        if (choice != 101)
            return;
        std::wstring problem;
        if (!store.deletePrompt(p.id, &problem))
        {
            error(problem);
            return;
        }
        int oldIndex = index;
        if (editing)
            back();
        else
            refreshList();
        changeIndex(oldIndex);
        say(L"已删除");
    }

    std::wstring rendered(const std::wstring &content, bool &tooLong)
    {
        TemplateContext context;
        GetLocalTime(&context.now);
        context.selection = selection;
        context.hasSelection = !selection.empty();
        return renderTemplate(content, context, &tooLong);
    }

    void renderPreview()
    {
        if (!preview || !get(IDC_PREVIEW))
            return;
        bool tooLong = false;
        auto content = rendered(controlText(get(IDC_EDITOR)), tooLong);
        if (tooLong)
            content = L"变量展开后的文本过长。请减少选区变量或使用“复制原文”。";
        HWND rich = get(IDC_PREVIEW);
        const bool visible = IsWindowVisible(rich) != FALSE;
        if (visible)
            SendMessageW(rich, WM_SETREDRAW, FALSE, 0);
        renderMarkdownPreview(rich, content, style.color, style.dpi);
        if (visible)
        {
            SendMessageW(rich, WM_SETREDRAW, TRUE, 0);
            RedrawWindow(rich, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW);
        }
    }

    void setPreview(bool value)
    {
        if (value && !get(IDC_PREVIEW))
        {
            if (!ensureRichEditLoaded() ||
                !add(richEditWindowClass(), IDC_PREVIEW, ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL))
            {
                say(L"无法载入系统预览控件。", true);
                return;
            }
            SetWindowTheme(get(IDC_PREVIEW), style.color.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        }
        preview = value;
        // Size RichEdit before populating it. Initial layout at 1x1 causes
        // unnecessary wrapping and invalidates intermediate styled ranges.
        layout();
        if (preview)
            renderPreview();
        SetFocus(get(preview ? IDC_PREVIEW : IDC_EDITOR));
    }

    void use(bool paste, bool raw = false)
    {
        std::wstring value;
        if (editing)
        {
            if (dirty && !save(false))
                return;
            value = controlText(get(IDC_EDITOR));
        }
        else
        {
            if (filter.search != controlText(get(IDC_SEARCH)))
                refreshList();
            Prompt p;
            if (!readSelected(p))
                return;
            value = std::move(p.content);
        }
        if (!raw)
        {
            bool tooLong = false;
            value = rendered(value, tooLong);
            if (tooLong)
            {
                say(L"变量展开过长，请减少选区变量或复制原文。", true);
                return;
            }
        }
        if (value.empty())
        {
            say(L"没有可用正文，请检查模板变量。", true);
            return;
        }
        if (!paste)
        {
            if (!copyText(wnd, value))
            {
                say(L"剪贴板正忙，请重试。", true);
                return;
            }
            if (pinned || editing)
                say(L"已复制");
            else
                close();
            return;
        }
        pasting = true;
        auto outcome = pasteText(wnd, destination, value);
        pasting = false;
        if (outcome == PasteResult::Unavailable)
        {
            destination = {};
            layout();
            say(L"原输入位置不可用，请选择复制。");
            return;
        }
        if (outcome == PasteResult::Failed)
        {
            say(L"粘贴失败，剪贴板正忙。", true);
            return;
        }
        if (outcome == PasteResult::Copied)
        {
            say(L"原输入位置不可用，已复制到剪贴板。");
            return;
        }
        if (!pinned)
            close();
        else
            say(L"已粘贴");
    }

    int popup(HMENU menu, int anchorId, POINT *where = nullptr)
    {
        RECT rect{};
        GetWindowRect(get(anchorId), &rect);
        POINT pt = where ? *where : POINT{rect.left, rect.bottom + px(3)};
        modal = true;
        int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, wnd, nullptr);
        DestroyMenu(menu);
        modal = false;
        return cmd;
    }

    void showFilter(int id)
    {
        const bool tags = id == IDC_TAG_FILTER;
        const auto kind = tags ? PromptFilterKind::Tag : PromptFilterKind::Category;
        std::vector<FacetCount> entries;
        std::wstring problem;
        if (!(tags ? store.listTags(entries, &problem) : store.listCategories(entries, &problem)))
        {
            error(problem);
            return;
        }
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, tags ? L"所有标签" : L"所有分类");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        if (entries.empty())
            AppendMenuW(menu, MF_GRAYED, 0, tags ? L"暂无标签" : L"暂无分类");
        int pos = 2;
        for (auto &item : entries)
        {
            auto name = item.name.empty() ? L"未分类" : menuLabel(item.name);
            std::wstring line = name + L"\t" + std::to_wstring(item.count);
            bool chosen = filter.filter == kind && filter.filterValue == item.name;
            AppendMenuW(menu, MF_STRING | (chosen ? MF_CHECKED : 0), pos++, line.c_str());
        }
        int choice = popup(menu, id);
        if (!choice)
            return;
        filter.filter = choice == 1 ? PromptFilterKind::All : kind;
        filter.filterValue = choice == 1 ? L"" : entries[choice - 2].name;
        refreshList();
        SetFocus(get(IDC_SEARCH));
    }

    void insertVariable()
    {
        static const wchar_t *variables[] = {L"{{date}}", L"{{time}}", L"{{datetime}}", L"{{selection}}"};
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"日期\t{{date}}");
        AppendMenuW(menu, MF_STRING, 2, L"时间\t{{time}}");
        AppendMenuW(menu, MF_STRING, 3, L"日期和时间\t{{datetime}}");
        AppendMenuW(menu, MF_STRING, 4, L"捕获的选区\t{{selection}}");
        int action = popup(menu, IDC_VARS);
        if (action <= 0 || action > 4)
            return;
        SetFocus(get(IDC_EDITOR));
        SendMessageW(get(IDC_EDITOR), EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(variables[action - 1]));
    }

    void more(POINT *where = nullptr)
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        if (!editing)
        {
            AppendMenuW(menu, MF_STRING, IDC_NEW, L"新建提示词\tCtrl+N");
            AppendMenuW(menu, MF_STRING, IDM_CLIPBOARD_NEW, L"从剪贴板新建\tCtrl+Shift+V");
            if (selected())
            {
                AppendMenuW(menu, MF_STRING, IDC_EDIT_PROMPT, L"编辑\tCtrl+E");
                AppendMenuW(menu, MF_STRING, IDC_QUICK_FAV, favorite() ? L"取消收藏\tCtrl+D" : L"收藏\tCtrl+D");
                AppendMenuW(menu, MF_STRING, IDC_QUICK_COPY, L"复制内容\tCtrl+Enter");
                AppendMenuW(menu, MF_STRING, IDM_COPY_RAW, L"复制原文\tCtrl+Shift+C");
                if (IsWindowEnabled(get(IDC_QUICK_PASTE)))
                    AppendMenuW(menu, MF_STRING, IDC_QUICK_PASTE, L"粘贴到原窗口\tEnter");
                AppendMenuW(menu, MF_STRING, IDC_REMOVE, L"删除…");
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        else
        {
            AppendMenuW(menu, MF_STRING, IDC_BACK, L"返回列表\tEsc");
            AppendMenuW(menu, MF_STRING, IDM_COPY_RAW, L"复制原文\tCtrl+Shift+C");
            AppendMenuW(menu, MF_STRING, IDC_NEW, L"新建提示词\tCtrl+N");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu, MF_STRING, IDM_IMPORT, L"导入 JSON…\tCtrl+O");
        AppendMenuW(menu, MF_STRING, IDM_EXPORT, L"导出 JSON…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_BACKUP, L"备份提示词库…");
        AppendMenuW(menu, MF_STRING, IDM_RESTORE, L"从备份恢复…");
        int choice = popup(menu, IDC_MORE, where);
        if (choice)
            act(choice);
    }

    void act(int id)
    {
        if (modal || closing)
            return;
        switch (id)
        {
        case IDC_QUICK_PASTE:
        case IDC_PASTE:
            use(true);
            break;
        case IDC_QUICK_COPY:
        case IDC_COPY:
            use(false);
            break;
        case IDM_COPY_RAW:
            use(false, true);
            break;
        case IDC_FAV:
        case IDC_QUICK_FAV:
            toggleFavorite();
            break;
        case IDC_REMOVE:
        case IDC_DELETE:
            remove();
            break;
        case IDC_BACK:
            back();
            break;
        case IDC_TAB_EDIT:
            setPreview(false);
            break;
        case IDC_TAB_PREVIEW:
            setPreview(true);
            break;
        case IDC_EDIT_PROMPT:
            editSelection();
            break;
        case IDC_MORE:
            more();
            break;
        case IDM_CLIPBOARD_NEW: {
            auto input = readTextForDraft(wnd);
            if (input.truncated)
                say(L"剪贴板文本超过 100 万字符，请分段保存。", true);
            else if (input.detail == L"busy")
                say(L"剪贴板正忙，请重试。", true);
            else if (trimWs(input.text).empty())
                say(L"剪贴板没有可用的文本。");
            else if (leave())
                captureDraft(input);
            break;
        }
        case IDC_CLOSE_PANEL:
            close();
            break;
        case IDC_VARS:
            insertVariable();
            break;
        case IDC_NEW_EMPTY:
        case IDC_NEW:
        case IDM_NEW:
            if (leave())
                startEditor({});
            break;
        case IDC_SAVE:
        case IDM_SAVE:
            save(false);
            break;
        case IDC_PIN_PANEL:
            pinned = !pinned;
            SetWindowPos(wnd, pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetWindowTextW(get(IDC_PIN_PANEL), pinned ? L"取消固定" : L"固定");
            refreshStyle();
            break;
        case IDC_CLEAR_SEARCH:
            SetWindowTextW(get(IDC_SEARCH), L"");
            SetFocus(get(IDC_SEARCH));
            refreshList();
            break;
        case IDC_ALL:
        case IDC_STARRED:
            filter.filter = id == IDC_ALL ? PromptFilterKind::All : PromptFilterKind::Favorites;
            filter.filterValue.clear();
            refreshList();
            SetFocus(get(IDC_SEARCH));
            break;
        case IDC_TAG_FILTER:
        case IDC_CATEGORIES:
            showFilter(id);
            break;
        case IDM_IMPORT:
        case IDM_EXPORT:
        case IDM_BACKUP:
        case IDM_RESTORE: {
            if (editing)
                back();
            if (editing || closing)
                return;
            modal = true;
            std::wstring result;
            bool ok = manageLibrary(wnd, store, path, id, result);
            modal = false;
            if (!store.isOpen())
            {
                close();
                return;
            }
            if (ok && (id == IDM_IMPORT || id == IDM_RESTORE))
            {
                filter = {};
                SetWindowTextW(get(IDC_SEARCH), L"");
                refreshList();
            }
            if (!result.empty())
                say(result, !ok);
            SetFocus(get(IDC_SEARCH));
            break;
        }
        }
    }

    bool shortcut(const MSG &msg)
    {
        if (modal || closing || ime)
            return false;
        if (!editing && msg.message == WM_SYSKEYDOWN && msg.wParam >= '1' && msg.wParam <= '9' &&
            (msg.lParam & (1LL << 29)) && !(msg.lParam & (1LL << 30)))
        {
            if (filter.search != controlText(get(IDC_SEARCH)))
                refreshList();
            int row = static_cast<int>(SendMessageW(get(IDC_LIST), LB_GETTOPINDEX, 0, 0)) +
                      static_cast<int>(msg.wParam - '1');
            RECT r{}, viewport{};
            GetClientRect(get(IDC_LIST), &viewport);
            if (row >= 0 && row < static_cast<int>(results.size()) &&
                SendMessageW(get(IDC_LIST), LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&r)) != LB_ERR &&
                r.top < viewport.bottom)
            {
                changeIndex(row);
                // Let Alt go before a Ctrl+V combination reaches an external app.
                pendingUse = results[row].id;
                releaseDeadline = GetTickCount64() + 1500;
                SetTimer(wnd, UseAfterAlt, 30, nullptr);
            }
            return true;
        }
        if (msg.message != WM_KEYDOWN || GetKeyState(VK_MENU) < 0)
            return false;
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        auto keyCode = msg.wParam;
        int id = GetDlgCtrlID(msg.hwnd);
        if (keyCode == VK_TAB && (id == IDC_EDITOR || id == IDC_PREVIEW))
        {
            HWND next = GetNextDlgTabItem(wnd, msg.hwnd, shift);
            if (next)
                SetFocus(next);
            return true;
        }
        if (keyCode == VK_ESCAPE)
        {
            if (editing)
            {
                if (preview)
                    setPreview(false);
                else
                    back();
            }
            else if (GetWindowTextLengthW(get(IDC_SEARCH)))
                act(IDC_CLEAR_SEARCH);
            else
                close();
            return true;
        }
        if (ctrl)
        {
            switch (keyCode)
            {
            case 'N':
                act(IDC_NEW);
                return true;
            case 'E':
                if (!editing)
                    editSelection();
                else
                    setPreview(!preview);
                return true;
            case 'S':
                if (editing)
                    save(false);
                else
                    act(IDM_BACKUP);
                return true;
            case 'D':
                toggleFavorite();
                return true;
            case 'O':
                act(IDM_IMPORT);
                return true;
            case 'P':
                act(IDC_PIN_PANEL);
                return true;
            case 'V':
                if (shift && !editing)
                {
                    act(IDM_CLIPBOARD_NEW);
                    return true;
                }
                break;
            case 'F':
                if (editing)
                    back();
                if (!editing && !closing)
                {
                    SetFocus(get(IDC_SEARCH));
                    SendMessageW(get(IDC_SEARCH), EM_SETSEL, 0, -1);
                }
                return true;
            case 'C':
                if (shift && (editing || selected()))
                {
                    use(false, true);
                    return true;
                }
                if (!editing && id == IDC_LIST)
                {
                    use(false);
                    return true;
                }
                break;
            case VK_RETURN:
                if (editing)
                {
                    if (save(false))
                        back();
                }
                else
                    use(false);
                return true;
            }
        }
        if (editing)
        {
            if (keyCode == VK_RETURN && (id == IDC_TITLE || id == IDC_CATEGORY || id == IDC_TAGS))
            {
                setPreview(false);
                return true;
            }
            if (id == IDC_EDITOR && keyCode == VK_RETURN)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                return true;
            }
            return false;
        }
        if (id != IDC_LIST && id != IDC_SEARCH)
            return false;
        if (keyCode == VK_RETURN)
        {
            if (msg.lParam & (1LL << 30))
                return true;
            use(IsWindowEnabled(get(IDC_QUICK_PASTE)) != FALSE);
            return true;
        }
        if (keyCode == VK_F2)
        {
            editSelection();
            return true;
        }
        if (id == IDC_LIST && keyCode == VK_DELETE)
        {
            remove();
            return true;
        }
        if (keyCode == VK_UP || keyCode == VK_DOWN)
        {
            if (filter.search != controlText(get(IDC_SEARCH)))
                refreshList();
            changeIndex(index + (keyCode == VK_UP ? -1 : 1));
            return true;
        }
        if (id == IDC_LIST && !ctrl && keyCode >= '0' && keyCode <= 'Z')
        {
            SetFocus(get(IDC_SEARCH));
            PostMessageW(get(IDC_SEARCH), msg.message, msg.wParam, msg.lParam);
            return true;
        }
        return false;
    }

    static LRESULT CALLBACK childProc(HWND child, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR control, DWORD_PTR ref)
    {
        auto &self = *reinterpret_cast<Panel *>(ref);
        const int id = static_cast<int>(control);
        if (msg == WM_PASTE && (id == IDC_EDITOR || id == IDC_TITLE || id == IDC_CATEGORY || id == IDC_TAGS))
        {
            // Standard Edit otherwise inserts a partial prompt and later
            // EN_CHANGE may autosave that prefix before the user notices.
            const auto input = readTextForDraft(self.wnd);
            DWORD first{}, last{};
            SendMessageW(child, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
            const auto limit = static_cast<size_t>(SendMessageW(child, EM_GETLIMITTEXT, 0, 0));
            const auto kept = static_cast<size_t>(GetWindowTextLengthW(child)) - (last - first);
            if (input.truncated || kept + input.text.size() > limit)
            {
                self.say(L"超过此处的长度限制，未粘贴。请缩短或分段保存。", true);
                return 0;
            }
            if (input.detail == L"busy")
            {
                self.say(L"剪贴板正忙，请重试。", true);
                return 0;
            }
            if (!input.text.empty())
                SendMessageW(child, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(input.text.c_str()));
            return 0;
        }
        if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && self.style.color.dark &&
            GetPropW(child, L"TBPP.Placeholder") && !GetWindowTextLengthW(child))
        {
            auto result = DefSubclassProc(child, msg, wp, lp);
            HDC dc = wp ? reinterpret_cast<HDC>(wp) : GetDC(child);
            RECT r{};
            GetClientRect(child, &r);
            r.left += self.px(2);
            auto cue = static_cast<const wchar_t *>(GetPropW(child, L"TBPP.Placeholder"));
            if (cue && *cue && dc)
                label(dc, self.style.body, self.style.color.subText, cue, r);
            if (!wp && dc)
                ReleaseDC(child, dc);
            return result;
        }
        if (msg == WM_IME_STARTCOMPOSITION)
            self.ime = true;
        if (msg == WM_IME_ENDCOMPOSITION || msg == WM_KILLFOCUS)
            self.ime = false;
        if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
            InvalidateRect(self.wnd, nullptr, FALSE);
        if (msg == WM_MOUSEMOVE && self.hovered != id)
        {
            self.hovered = id;
            TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, child, 0};
            TrackMouseEvent(&e);
            if (button(id))
                InvalidateRect(child, nullptr, FALSE);
        }
        if (msg == WM_MOUSELEAVE)
        {
            self.hovered = 0;
            if (id == IDC_LIST)
                self.hotRow = -1;
            InvalidateRect(child, nullptr, FALSE);
        }
        if (id == IDC_LIST && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONUP))
        {
            auto hit = SendMessageW(child, LB_ITEMFROMPOINT, 0, lp);
            int row = HIWORD(hit) ? -1 : LOWORD(hit);
            RECT r{};
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (row >= 0 &&
                (SendMessageW(child, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&r)) == LB_ERR || !PtInRect(&r, pt)))
                row = -1;
            if (row != self.hotRow)
            {
                self.hotRow = row;
                InvalidateRect(child, nullptr, FALSE);
            }
            if (msg == WM_RBUTTONUP && row >= 0)
            {
                self.changeIndex(row);
                ClientToScreen(child, &pt);
                self.more(&pt);
                return 0;
            }
            if (msg == WM_LBUTTONDOWN && row >= 0 && pt.x >= r.right - self.px(47) && pt.y <= r.top + self.px(33))
            {
                self.changeIndex(row);
                self.toggleFavorite();
                return 0;
            }
        }
        if (msg == WM_NCDESTROY)
        {
            RemovePropW(child, L"TBPP.Placeholder");
            RemoveWindowSubclass(child, childProc, control);
        }
        return DefSubclassProc(child, msg, wp, lp);
    }

    bool prepareView(OpenMode mode, const CaptureResult &capture, bool initial)
    {
        if (initial)
        {
            Draft recovery;
            if (loadDraft(path, recovery))
            {
                // Recovery is always a separate copy, even after a database restore.
                recovery.prompt.id = 0;
                startEditor(recovery.prompt, &recovery);
                if (mode != OpenMode::Capture)
                    return true;
            }
        }
        if (mode == OpenMode::Capture && editing && dirty)
        {
            // An incoming capture must never displace a draft or be silently
            // discarded because an earlier edit is waiting for recovery.
            if (capture.truncated || trimWs(capture.text).empty())
            {
                say(capture.truncated ? L"选区太长，请分段保存。当前草稿已保留。" :
                                       L"未取得选区，当前草稿已保留。", true);
                return false;
            }
            Prompt incoming;
            incoming.sourceApp = capture.sourceApp;
            incoming.content = capture.text;
            std::wstring problem;
            if (!store.addPrompt(incoming, &problem))
            {
                say(L"无法保存新选区。" + problem, true);
                return false;
            }
            say(L"选区已另存为新提示词，当前草稿已保留。");
            return true;
        }
        if (mode != OpenMode::Browse)
        {
            if (!leave())
                return false;
            if (mode == OpenMode::Capture)
                captureDraft(capture);
            else
                startEditor({});
        }
        else if (!editing)
        {
            refreshList();
            fitInitialContent(!initial);
            focusField(IDC_SEARCH);
            SendMessageW(get(IDC_SEARCH), EM_SETSEL, 0, -1);
        }
        else
            focusField(preview ? IDC_PREVIEW : IDC_EDITOR);
        return true;
    }

    bool activate(OpenMode mode, const Destination &dest, const CaptureResult &capture, bool initial)
    {
        if (modal || closing)
            return false;
        destination = dest.valid() ? dest : Destination{};
        if (!editing && mode != OpenMode::Capture)
            selection.clear();
        if (!initial && !pinned)
            anchor = activationPoint(destination);
        if (!initial && editing)
            layout(); // The paste target can change while an editor stays open.

        // Resolve drafts, list height and the side of the caret *before*
        // making the HWND visible. Reuse this path for a forwarded launch.
        const bool accepted = prepareView(mode, capture, initial);
        if (!wnd || closing)
            return false;
        BOOL cloak = TRUE;
        const bool cloaked = initial &&
            SUCCEEDED(DwmSetWindowAttribute(wnd, DWMWA_CLOAK, &cloak, sizeof(cloak)));
        ShowWindow(wnd, IsIconic(wnd) ? SW_RESTORE : SW_SHOW);
        if (launchFocus)
        {
            SetFocus(get(launchFocus));
            launchFocus = 0;
        }
        if (initial)
        {
            // WS_CLIPCHILDREN requires an explicit synchronous child paint.
            // The same single-position path also works without DWM.
            RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME |
                                               RDW_ALLCHILDREN | RDW_UPDATENOW);
            GdiFlush();
            if (cloaked)
            {
                cloak = FALSE;
                DwmSetWindowAttribute(wnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
            }
        }
        SetForegroundWindow(wnd);
        armed = GetForegroundWindow() == wnd;
        return accepted;
    }

    LRESULT dispatch(UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_CREATE: {
            std::wstring problem;
            if (!store.open(path, &problem) && !recoverLibrary(wnd, store, path, problem))
                return -1;
            if (!createChildren())
                return -1;
            if (!SetPropW(wnd, key.c_str(), reinterpret_cast<HANDLE>(1)))
                return -1;
            if (controller && IsWindow(controller))
                SetPropW(wnd, kControllerProperty, controller);
            refreshStyle();
            ready = true;
            return 0;
        }
        case WM_DESTROY:
            ready = false;
            RemovePropW(wnd, key.c_str());
            RemovePropW(wnd, kControllerProperty);
            stopSaving();
            store.close();
            PostQuitMessage(0);
            return 0;
        case WM_CLOSE:
            close();
            return 0;
        case WM_QUERYENDSESSION:
            if (dirty)
                writeDraft();
            return TRUE;
        case WM_ENDSESSION:
            if (wp && dirty)
                writeDraft();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) != WA_INACTIVE)
                armed = true;
            else if (armed && ready && !editing && !modal && !pinned && !pasting)
                PostMessageW(wnd, kDismiss, 0, 0);
            break;
        case kDismiss:
            if (!editing && !modal && !pinned && !pasting && GetForegroundWindow() != wnd &&
                GetWindow(GetForegroundWindow(), GW_OWNER) != wnd)
                close();
            return 0;
        case WM_COPYDATA: {
            OpenMode mode{};
            Destination dest;
            CaptureResult capture;
            if (!ready || modal || !IsWindowEnabled(wnd) ||
                !decodeLaunch(reinterpret_cast<const COPYDATASTRUCT *>(lp), mode, dest, capture))
                return FALSE;
            return activate(mode, dest, capture, false) ? TRUE : FALSE;
        }
        case WM_NCCALCSIZE:
            if (wp)
                return 0;
            break;
        case WM_EXITSIZEMOVE:
            resized = true;
            break;
        case WM_NCHITTEST: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(wnd, &p);
            const int edge = px(5);
            if (!IsZoomed(wnd))
            {
                if (p.y < edge)
                    return p.x < edge ? HTTOPLEFT : (p.x >= width - edge ? HTTOPRIGHT : HTTOP);
                if (p.y >= height - edge)
                    return p.x < edge ? HTBOTTOMLEFT : (p.x >= width - edge ? HTBOTTOMRIGHT : HTBOTTOM);
                if (p.x < edge)
                    return HTLEFT;
                if (p.x >= width - edge)
                    return HTRIGHT;
            }
            if (p.y < px(47) && p.x < width - px(editing ? 155 : 205) && (!editing || p.x > px(46)))
                return HTCAPTION;
            return HTCLIENT;
        }
        case WM_GETMINMAXINFO: {
            auto mm = reinterpret_cast<MINMAXINFO *>(lp);
            mm->ptMinTrackSize = {px(kMinWidth), px(kMinHeight)};
            return 0;
        }
        case WM_DPICHANGED: {
            if (placing)
                return 0;
            auto &r = *reinterpret_cast<RECT *>(lp);
            SetWindowPos(wnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            if (ready)
                refreshStyle();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            if (ready)
                refreshStyle();
            return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED && ready)
                layout();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(wnd, &ps);
            if (width && height)
                paint(dc);
            EndPaint(wnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            if (width && height)
                paint(reinterpret_cast<HDC>(wp));
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wp);
            bool list = msg == WM_CTLCOLORLISTBOX;
            SetTextColor(dc, style.color.text);
            SetBkColor(dc, list ? style.color.bg : style.color.inputBg);
            return reinterpret_cast<LRESULT>(list ? style.background : style.input);
        }
        case WM_DRAWITEM:
            if (wp && lp && style.body)
            {
                drawItem(*reinterpret_cast<DRAWITEMSTRUCT *>(lp));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!editing && PtInRect(&searchBox, p))
                SetFocus(get(IDC_SEARCH));
            if (editing)
            {
                if (PtInRect(&titleBox, p))
                    SetFocus(get(IDC_TITLE));
                if (PtInRect(&categoryBox, p))
                    SetFocus(get(IDC_CATEGORY));
                if (PtInRect(&tagsBox, p))
                    SetFocus(get(IDC_TAGS));
                if (PtInRect(&bodyBox, p))
                    SetFocus(get(preview ? IDC_PREVIEW : IDC_EDITOR));
            }
            return 0;
        }
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wp) == get(IDC_LIST))
            {
                more();
                return 0;
            }
            break;
        case WM_TIMER:
            KillTimer(wnd, wp);
            if (wp == UseAfterAlt && !editing && selected() && results[index].id == pendingUse)
            {
                if (GetKeyState(VK_MENU) < 0 && GetTickCount64() < releaseDeadline)
                {
                    SetTimer(wnd, UseAfterAlt, 30, nullptr);
                }
                else if (GetKeyState(VK_MENU) >= 0 && GetForegroundWindow() == wnd)
                {
                    pendingUse = 0;
                    use(IsWindowEnabled(get(IDC_QUICK_PASTE)) != FALSE);
                }
                return 0;
            }
            if (wp == Search && !editing)
                refreshList();
            if (wp == Notify && !savingError)
                say(L"");
            if (wp == Checkpoint)
            {
                checkpointPending = false;
                if (dirty && !ime)
                    writeDraft();
            }
            if (wp == Autosave && dirty)
            {
                if (ime || modal)
                    SetTimer(wnd, Autosave, 500, nullptr);
                else
                    save(true);
            }
            return 0;
        case WM_COMMAND: {
            if (!ready || closing)
                return 0;
            int id = LOWORD(wp), code = HIWORD(wp);
            if (code == EN_MAXTEXT)
            {
                say(L"已达到长度上限。请分段保存。", true);
                return 0;
            }
            if (id == IDCANCEL)
            {
                if (editing)
                    back();
                else
                    close();
                return 0;
            }
            if (code == EN_CHANGE && !suppress)
            {
                if (id == IDC_SEARCH && !editing)
                {
                    SetTimer(wnd, Search, 65, nullptr);
                    if (IsWindowVisible(get(IDC_CLEAR_SEARCH)) != (GetWindowTextLengthW(get(IDC_SEARCH)) > 0))
                        layout();
                }
                else if (id == IDC_TITLE || id == IDC_CATEGORY || id == IDC_TAGS || id == IDC_EDITOR)
                    changed();
                return 0;
            }
            if (id == IDC_LIST)
            {
                if (code == LBN_SELCHANGE)
                {
                    index = static_cast<int>(SendMessageW(get(IDC_LIST), LB_GETCURSEL, 0, 0));
                    InvalidateRect(get(IDC_QUICK_FAV), nullptr, FALSE);
                }
                else if (code == LBN_DBLCLK)
                    use(IsWindowEnabled(get(IDC_QUICK_PASTE)) != FALSE);
                return 0;
            }
            if (code == BN_CLICKED || !lp)
            {
                act(id);
                return 0;
            }
            break;
        }
        }
        return DefWindowProcW(wnd, msg, wp, lp);
    }

    static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
    {
        auto panel = reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            panel = static_cast<Panel *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
            panel->wnd = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(panel));
        }
        if (!panel)
            return DefWindowProcW(window, msg, wp, lp);
        auto result = panel->dispatch(msg, wp, lp);
        if (msg == WM_NCDESTROY)
        {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            panel->wnd = nullptr;
        }
        return result;
    }

  public:
    Panel(HINSTANCE app, std::wstring database, HWND host)
        : controller(host), instance(app), path(std::move(database)), key(instanceKey(path))
    {
    }

    int run(OpenMode mode, const Destination &dest, const CaptureResult &capture)
    {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance;
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        wc.lpfnWndProc = proc;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWindowClass;
        if (!RegisterClassExW(&wc))
            return 1;
        anchor = activationPoint(dest);
        style.dpi = dpiAt(anchor, 96);
        auto r = placePanel(anchor, px(kDefaultWidth), px(kDefaultHeight), px(10));
        DWORD flags = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN;
        if (!CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW, kWindowClass, kAppTitle, flags, r.left, r.top,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, this))
            return 1;
        bool accepted = activate(mode, dest, capture, true);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            if (shortcut(msg))
                continue;
            if (IsDialogMessageW(wnd, &msg))
                continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return accepted ? 0 : 3;
    }
};

} // namespace

int runGuiApp(HINSTANCE instance, const std::wstring &dbPath, HWND controller, OpenMode mode,
              const Destination &destination, const CaptureResult &capture)
{
    WriterGuard writer(dbPath);
    if (!writer.acquired())
    {
        if (!forwardLaunch(dbPath, mode, destination, capture))
        {
            MessageBoxW(nullptr, L"提示词库正忙，请在当前操作结束后再试。", kAppTitle, MB_OK | MB_ICONINFORMATION);
            return 1;
        }
        return 0;
    }
    INITCOMMONCONTROLSEX controlsInit{sizeof(controlsInit), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controlsInit);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok)
        return 1;
    int code = Panel(instance, dbPath, controller).run(mode, destination, capture);
    Gdiplus::GdiplusShutdown(token);
    return code;
}
} // namespace tbpp

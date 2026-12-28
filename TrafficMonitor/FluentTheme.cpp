// FluentTheme.cpp: 设置对话框的 Fluent 视觉与系统主题适配实现
#include "stdafx.h"
#include "FluentTheme.h"
#include "BaseDialog.h"
#include <map>
#include <vector>

#pragma comment(lib, "uxtheme.lib")

namespace
{
    typedef HRESULT(WINAPI* PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
    typedef HRESULT(WINAPI* PFN_DwmIsCompositionEnabled)(BOOL*);
    typedef HRESULT(WINAPI* PFN_DwmGetColorizationColor)(DWORD*, BOOL*);
    typedef UINT(WINAPI* PFN_GetDpiForWindow)(HWND);

    struct DwmApi
    {
        PFN_DwmSetWindowAttribute set_window_attribute{ nullptr };
        PFN_DwmIsCompositionEnabled is_composition_enabled{ nullptr };
        PFN_DwmGetColorizationColor get_colorization_color{ nullptr };
        bool loaded{ false };
    };

    const DwmApi& GetDwmApi()
    {
        static DwmApi api;
        if (!api.loaded)
        {
            api.loaded = true;
            HMODULE hDwm = ::LoadLibraryW(L"dwmapi.dll");
            if (hDwm != nullptr)
            {
                api.set_window_attribute = reinterpret_cast<PFN_DwmSetWindowAttribute>(::GetProcAddress(hDwm, "DwmSetWindowAttribute"));
                api.is_composition_enabled = reinterpret_cast<PFN_DwmIsCompositionEnabled>(::GetProcAddress(hDwm, "DwmIsCompositionEnabled"));
                api.get_colorization_color = reinterpret_cast<PFN_DwmGetColorizationColor>(::GetProcAddress(hDwm, "DwmGetColorizationColor"));
            }
        }
        return api;
    }

    // 仅用于读取本进程内窗口的 DPI，不修改系统设置
    DWORD GetDpiForWindowSafe(HWND hwnd)
    {
        static PFN_GetDpiForWindow fn = nullptr;
        static bool resolved = false;
        if (!resolved)
        {
            resolved = true;
            HMODULE hUser = ::GetModuleHandleW(L"user32.dll");
            if (hUser != nullptr)
                fn = reinterpret_cast<PFN_GetDpiForWindow>(::GetProcAddress(hUser, "GetDpiForWindow"));
        }
        if (fn != nullptr && hwnd != nullptr)
        {
            UINT dpi = fn(hwnd);
            if (dpi >= 96 && dpi <= 960)
                return dpi;
        }
        return 96;
    }

    BOOL CALLBACK SetChildFontProc(HWND hwnd, LPARAM lParam)
    {
        ::SendMessageW(hwnd, WM_SETFONT, static_cast<WPARAM>(lParam), MAKELPARAM(FALSE, 0));
        return TRUE;
    }

    struct ControlThemeContext
    {
        bool dark;
        int count;
    };

    // 深色模式下让编辑框/下拉框/复选与单选按钮响应 WM_CTLCOLOR 自定义颜色；
    // 浅色模式恢复系统视觉样式（空字符串表示不应用主题）。
    BOOL CALLBACK ControlThemeProc(HWND hwnd, LPARAM lParam)
    {
        ControlThemeContext* ctx = reinterpret_cast<ControlThemeContext*>(lParam);
        wchar_t class_name[64]{};
        if (::GetClassNameW(hwnd, class_name, _countof(class_name)) == 0)
            return TRUE;
        bool reset = false;
        if (_wcsicmp(class_name, L"Edit") == 0 || _wcsicmp(class_name, L"ComboBox") == 0)
        {
            reset = ctx->dark;
        }
        else if (_wcsicmp(class_name, L"Button") == 0)
        {
            LONG style = ::GetWindowLongW(hwnd, GWL_STYLE);
            LONG type = style & BS_TYPEMASK;
            // 复选框/单选框/分组框：关闭视觉样式后文字颜色遵循 WM_CTLCOLORBTN
            bool check_like = type == BS_CHECKBOX || type == BS_AUTOCHECKBOX || type == BS_RADIOBUTTON ||
                type == BS_AUTORADIOBUTTON || type == BS_3STATE || type == BS_AUTO3STATE || type == BS_GROUPBOX;
            if (check_like)
                reset = ctx->dark;
        }
        else
        {
            return TRUE;
        }
        ::SetWindowTheme(hwnd, reset ? L"" : nullptr, reset ? L"" : nullptr);
        ++ctx->count;
        return TRUE;
    }
}

CFluentTheme& CFluentTheme::Instance()
{
    static CFluentTheme instance;
    return instance;
}

CFluentTheme::CFluentTheme()
{
    Refresh();
}

void CFluentTheme::Refresh()
{
    m_high_contrast = ReadHighContrast();
    m_dwm_available = QueryDwmAvailable();
    m_dark = ReadSystemDarkMode();
    LoadEnvOverride();
    if (m_env_override)
        m_dark = m_force_dark;
    UpdatePalette();
}

void CFluentTheme::LoadEnvOverride()
{
    m_env_override = false;
    wchar_t value[32]{};
    DWORD len = ::GetEnvironmentVariableW(L"TBPP_THEME", value, _countof(value));
    if (len > 0 && len < _countof(value))
    {
        if (_wcsicmp(value, L"dark") == 0)
        {
            m_env_override = true;
            m_force_dark = true;
        }
        else if (_wcsicmp(value, L"light") == 0)
        {
            m_env_override = true;
            m_force_dark = false;
        }
    }
}

bool CFluentTheme::ReadSystemDarkMode()
{
    DWORD value = 1;    // 1 = 浅色（AppsUseLightTheme）
    DWORD size = sizeof(value);
    if (::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
    {
        return value == 0;
    }
    return false;
}

COLORREF CFluentTheme::ReadAccentColor()
{
    COLORREF accent = RGB(0, 120, 212);
    const DwmApi& dwm = GetDwmApi();
    if (dwm.get_colorization_color != nullptr)
    {
        DWORD color = 0;
        BOOL opaque = FALSE;
        if (SUCCEEDED(dwm.get_colorization_color(&color, &opaque)))
        {
            // 0xAARRGGBB
            COLORREF c = RGB((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF);
            if (c != RGB(0, 0, 0))
                accent = c;
        }
    }
    // AccentColor 注册表值为 0xAABBGGRR，通常比颜色化颜色更贴近“设置”里的强调色
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor",
        RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
    {
        COLORREF c = RGB(value & 0xFF, (value >> 8) & 0xFF, (value >> 16) & 0xFF);
        if (c != RGB(0, 0, 0))
            accent = c;
    }
    return accent;
}

bool CFluentTheme::ReadHighContrast()
{
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0))
        return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    return false;
}

bool CFluentTheme::QueryDwmAvailable()
{
    const DwmApi& dwm = GetDwmApi();
    if (dwm.is_composition_enabled == nullptr)
        return false;
    BOOL enabled = FALSE;
    if (SUCCEEDED(dwm.is_composition_enabled(&enabled)))
        return enabled != FALSE;
    return false;
}

void CFluentTheme::UpdatePalette()
{
    COLORREF accent = ReadAccentColor();
    if (m_dark)
    {
        // 深色背景上保证强调色可读
        double lum = 0.299 * GetRValue(accent) + 0.587 * GetGValue(accent) + 0.114 * GetBValue(accent);
        if (lum < 110.0)
            accent = Blend(accent, RGB(255, 255, 255), 0.45);
        m_colors.window_bg = RGB(32, 32, 32);
        m_colors.control_bg = RGB(43, 43, 43);
        m_colors.text = RGB(255, 255, 255);
        m_colors.text_disabled = RGB(138, 138, 138);
        m_colors.accent = accent;
        m_colors.border = RGB(80, 80, 80);
        m_colors.hot_bg = RGB(50, 50, 50);
        m_colors.selection_bg = accent;
    }
    else
    {
        double lum = 0.299 * GetRValue(accent) + 0.587 * GetGValue(accent) + 0.114 * GetBValue(accent);
        if (lum > 200.0)
            accent = Blend(accent, RGB(0, 0, 0), 0.35);
        m_colors.window_bg = RGB(249, 249, 249);
        m_colors.control_bg = RGB(255, 255, 255);
        m_colors.text = RGB(27, 27, 27);
        m_colors.text_disabled = RGB(120, 120, 120);
        m_colors.accent = accent;
        m_colors.border = RGB(204, 204, 204);
        m_colors.hot_bg = RGB(238, 238, 238);
        m_colors.selection_bg = accent;
    }
    if (m_bg_brush.GetSafeHandle() != nullptr)
        m_bg_brush.DeleteObject();
    m_bg_brush.CreateSolidBrush(m_colors.window_bg);
    if (m_ctrl_brush.GetSafeHandle() != nullptr)
        m_ctrl_brush.DeleteObject();
    m_ctrl_brush.CreateSolidBrush(m_colors.control_bg);
}

HBRUSH CFluentTheme::BgBrush() const
{
    return static_cast<HBRUSH>(m_bg_brush.GetSafeHandle());
}

HBRUSH CFluentTheme::CtrlBrush() const
{
    return static_cast<HBRUSH>(m_ctrl_brush.GetSafeHandle());
}

COLORREF CFluentTheme::Blend(COLORREF a, COLORREF b, double t)
{
    auto mix = [t](int x, int y) { return static_cast<int>(x + (y - x) * t + 0.5); };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

void CFluentTheme::SetDarkTitleBar(HWND hwnd, bool dark)
{
    const DwmApi& dwm = GetDwmApi();
    if (dwm.set_window_attribute == nullptr)
        return;
    BOOL value = dark ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE：Windows 10 2004+ 为 20，更早的版本为 19
    HRESULT hr = dwm.set_window_attribute(hwnd, 20, &value, sizeof(value));
    if (FAILED(hr))
        dwm.set_window_attribute(hwnd, 19, &value, sizeof(value));
}

void CFluentTheme::ApplyTitleBar(HWND hwnd, bool dark)
{
    if (hwnd == nullptr || !::IsWindow(hwnd))
        return;
    if (!m_dwm_available)
        return;     // DWM 不可用时安全回退：保持系统标题栏
    SetDarkTitleBar(hwnd, dark);
}

void CFluentTheme::ApplyWindowCorner(HWND hwnd)
{
    if (hwnd == nullptr || !::IsWindow(hwnd))
        return;
    const DwmApi& dwm = GetDwmApi();
    if (dwm.set_window_attribute == nullptr)
        return;
    // DWMWA_WINDOW_CORNER_PREFERENCE = 33, DWMWCP_ROUND = 2；Windows 11 以下返回失败，静默忽略
    DWORD preference = 2;
    dwm.set_window_attribute(hwnd, 33, &preference, sizeof(preference));
}

DWORD CFluentTheme::GetWindowDpi(HWND hwnd)
{
    return GetDpiForWindowSafe(hwnd);
}

HFONT CFluentTheme::GetFont(HWND hwnd)
{
    int dpi = static_cast<int>(GetWindowDpi(hwnd));
    if (dpi < 96)
        dpi = 96;
    auto it = m_fonts.find(dpi);
    if (it != m_fonts.end())
        return it->second;
    // Segoe UI 缺中文字形，GDI 字体链接回退到微软雅黑时字宽约大 7%，会裁切固定宽度标签；
    // 高度减 1 像素可保持与原对话框布局一致（96 DPI 为 11px，120 DPI 为 14px）。
    int font_height = ::MulDiv(9, dpi, 72) - 1;
    if (font_height < 9)
        font_height = 9;
    HFONT hFont = ::CreateFontW(
        -font_height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (hFont == nullptr)
        return nullptr;
    m_fonts[dpi] = hFont;
    return hFont;
}

void CFluentTheme::ApplyFontToChildren(CWnd* pDlg, HFONT hFont)
{
    if (pDlg == nullptr || pDlg->GetSafeHwnd() == nullptr || hFont == nullptr)
        return;
    ::EnumChildWindows(pDlg->GetSafeHwnd(), SetChildFontProc, reinterpret_cast<LPARAM>(hFont));
}

HFONT CFluentTheme::CaptureDialogFont(CWnd* pDlg)
{
    if (pDlg == nullptr || pDlg->GetSafeHwnd() == nullptr)
        return nullptr;
    HWND child = ::GetWindow(pDlg->GetSafeHwnd(), GW_CHILD);
    if (child != nullptr)
    {
        HFONT hFont = reinterpret_cast<HFONT>(::SendMessageW(child, WM_GETFONT, 0, 0));
        if (hFont != nullptr)
            return hFont;
    }
    return static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));
}

void CFluentTheme::RestoreDialogFont(CWnd* pDlg, HFONT hOldFont)
{
    if (pDlg == nullptr || pDlg->GetSafeHwnd() == nullptr || hOldFont == nullptr)
        return;
    pDlg->SetFont(CFont::FromHandle(hOldFont));
    ApplyFontToChildren(pDlg, hOldFont);
}

void CFluentTheme::ApplyToDialog(CWnd* pDlg)
{
    if (pDlg == nullptr || pDlg->GetSafeHwnd() == nullptr)
        return;
    HWND hwnd = pDlg->GetSafeHwnd();
    if (m_high_contrast)
    {
        // 高对比度：退回系统默认标题栏与控件主题，不应用自定义颜色/字体
        ApplyTitleBar(hwnd, false);
        ControlThemeContext ctx{ false, 0 };
        ::EnumChildWindows(hwnd, ControlThemeProc, reinterpret_cast<LPARAM>(&ctx));
        return;
    }
    ApplyTitleBar(hwnd, m_dark);
    ApplyWindowCorner(hwnd);
    HFONT hFont = GetFont(hwnd);
    if (hFont != nullptr)
    {
        pDlg->SetFont(CFont::FromHandle(hFont));
        ApplyFontToChildren(pDlg, hFont);
    }
    ControlThemeContext ctx{ m_dark, 0 };
    ::EnumChildWindows(hwnd, ControlThemeProc, reinterpret_cast<LPARAM>(&ctx));
    pDlg->Invalidate(TRUE);
}

HBRUSH CFluentTheme::HandleCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor, HBRUSH fallback)
{
    if (!IsEnabled() || pDC == nullptr || pWnd == nullptr)
        return fallback;
    switch (nCtlColor)
    {
    case CTLCOLOR_DLG:
        pDC->SetBkColor(m_colors.window_bg);
        return BgBrush();
    case CTLCOLOR_STATIC:
    case CTLCOLOR_BTN:
    {
        pDC->SetBkMode(TRANSPARENT);
        bool enabled = pWnd->IsWindowEnabled() != FALSE;
        pDC->SetTextColor(enabled ? m_colors.text : m_colors.text_disabled);
        return BgBrush();
    }
    case CTLCOLOR_EDIT:
    case CTLCOLOR_LISTBOX:
    {
        pDC->SetBkMode(OPAQUE);
        pDC->SetBkColor(m_colors.control_bg);
        pDC->SetTextColor(pWnd->IsWindowEnabled() ? m_colors.text : m_colors.text_disabled);
        return CtrlBrush();
    }
    case CTLCOLOR_SCROLLBAR:
        return BgBrush();
    default:
        return fallback;
    }
}

void CFluentTheme::DrawFocusFrame(CDC* pDC, const CRect& rc, bool focused) const
{
    if (pDC == nullptr || !focused)
        return;
    CPen pen(PS_SOLID, 2, m_colors.accent);
    CPen* oldPen = pDC->SelectObject(&pen);
    CBrush* oldBrush = static_cast<CBrush*>(pDC->SelectStockObject(NULL_BRUSH));
    pDC->Rectangle(rc);
    pDC->SelectObject(oldBrush);
    pDC->SelectObject(oldPen);
}

void CFluentDialogState::Apply(CWnd* pDlg, COLORREF original_bg)
{
    if (pDlg == nullptr || pDlg->GetSafeHwnd() == nullptr)
        return;
    CFluentTheme& theme = CFluentTheme::Instance();
    theme.Refresh();
    CBaseDialog* pBase = dynamic_cast<CBaseDialog*>(pDlg);
    if (theme.IsEnabled())
    {
        if (m_prev_font == nullptr)
            m_prev_font = theme.CaptureDialogFont(pDlg);
        m_applied = true;
        if (pBase != nullptr)
            pBase->SetBackgroundColor(theme.Colors().window_bg, FALSE);
        theme.ApplyToDialog(pDlg);
    }
    else
    {
        // 高对比度：恢复系统默认背景、标题栏、控件主题与原始字体
        m_applied = false;
        if (pBase != nullptr)
            pBase->SetBackgroundColor(original_bg, FALSE);
        theme.ApplyToDialog(pDlg);
        if (m_prev_font != nullptr)
            theme.RestoreDialogFont(pDlg, m_prev_font);
    }
    pDlg->Invalidate(TRUE);
}

HBRUSH CFluentDialogState::OnCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor, HBRUSH fallback)
{
    if (!m_applied)
        return fallback;
    return CFluentTheme::Instance().HandleCtlColor(pDC, pWnd, nCtlColor, fallback);
}

// FluentTheme.h: 设置对话框的 Fluent 视觉与系统主题适配
// 仅使用公开 Win32 API（DWM 属性、系统参数、注册表读取），不修改系统设置。
#pragma once
#include <afxwin.h>
#include <map>

// Fluent 主题调色板
struct FluentThemeColors
{
    COLORREF window_bg{ RGB(249, 249, 249) };       // 对话框背景
    COLORREF control_bg{ RGB(255, 255, 255) };      // 输入框/列表背景
    COLORREF text{ RGB(27, 27, 27) };               // 主文字
    COLORREF text_disabled{ RGB(120, 120, 120) };   // 禁用文字
    COLORREF accent{ RGB(0, 120, 212) };            // 系统强调色
    COLORREF border{ RGB(204, 204, 204) };          // 边框
    COLORREF hot_bg{ RGB(238, 238, 238) };          // 悬停/选中背景
    COLORREF selection_bg{ RGB(0, 120, 212) };      // 选区背景
};

// Fluent 主题管理器（进程内单例）
// 支持：系统深浅色、系统强调色、高对比度检测、DWM 可用性检测、按 DPI 缩放的 Segoe UI 字体、
//       安全深色标题栏与圆角、WM_CTLCOLOR 颜色辅助、颜色变化后 Refresh 重新应用。
// 截图验收覆盖：环境变量 TBPP_THEME=light|dark（高对比度下仍以系统默认绘制为准）。
class CFluentTheme
{
public:
    static CFluentTheme& Instance();

    // 重新读取系统主题状态（深浅色/强调色/高对比度/DWM/环境变量覆盖）
    void Refresh();
    bool IsDark() const { return m_dark; }
    bool IsHighContrast() const { return m_high_contrast; }
    bool IsDwmAvailable() const { return m_dwm_available; }
    bool IsEnvOverride() const { return m_env_override; }
    // 高对比度时退回系统默认绘制，不应用自定义颜色/字体/标题栏
    bool IsEnabled() const { return !m_high_contrast; }
    const FluentThemeColors& Colors() const { return m_colors; }

    // 应用主题到对话框：标题栏深浅、Win11 圆角、Segoe UI 字体、控件主题切换、重绘
    // 高对比度时只恢复默认标题栏，不修改颜色与字体
    void ApplyToDialog(CWnd* pDlg);

    // 深色/浅色标题栏；DWM 不可用或系统不支持时安全回退（不改变标题栏）
    void ApplyTitleBar(HWND hwnd, bool dark);
    // Win11 窗口圆角（DWMWA_WINDOW_CORNER_PREFERENCE），失败时静默忽略
    void ApplyWindowCorner(HWND hwnd);

    // Segoe UI 字体，按窗口 DPI 缩放（缓存）
    HFONT GetFont(HWND hwnd);
    void ApplyFontToChildren(CWnd* pDlg, HFONT hFont);
    // 记录/恢复对话框原始字体（用于高对比度回退）
    HFONT CaptureDialogFont(CWnd* pDlg);
    void RestoreDialogFont(CWnd* pDlg, HFONT hOldFont);

    // WM_CTLCOLOR 辅助：设置文字/背景色并返回画刷；高对比度时原样返回 fallback
    HBRUSH HandleCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor, HBRUSH fallback);

    // 强调色焦点框（自绘控件使用）
    void DrawFocusFrame(CDC* pDC, const CRect& rc, bool focused) const;
    static COLORREF Blend(COLORREF a, COLORREF b, double t);

private:
    CFluentTheme();
    CFluentTheme(const CFluentTheme&) = delete;
    CFluentTheme& operator=(const CFluentTheme&) = delete;

    static bool ReadSystemDarkMode();
    static COLORREF ReadAccentColor();
    static bool ReadHighContrast();
    static bool QueryDwmAvailable();
    static DWORD GetWindowDpi(HWND hwnd);
    static void SetDarkTitleBar(HWND hwnd, bool dark);
    void LoadEnvOverride();
    void UpdatePalette();
    HBRUSH BgBrush() const;
    HBRUSH CtrlBrush() const;

    bool m_dark{ false };
    bool m_high_contrast{ false };
    bool m_dwm_available{ false };
    bool m_env_override{ false };
    bool m_force_dark{ false };
    FluentThemeColors m_colors;
    CBrush m_bg_brush;
    CBrush m_ctrl_brush;
    std::map<int, HFONT> m_fonts;     // 按 DPI 缓存的 Segoe UI 字体（进程生命周期内有效）
};

// 每个设置对话框持有的轻量状态：应用/刷新主题、保存原始字体用于高对比度回退
class CFluentDialogState
{
public:
    // original_bg 为对话框原有背景色（(COLORREF)-1 表示使用系统默认）
    void Apply(CWnd* pDlg, COLORREF original_bg);
    HBRUSH OnCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor, HBRUSH fallback);
    bool IsApplied() const { return m_applied; }

private:
    HFONT m_prev_font{ nullptr };
    bool m_applied{ false };
};

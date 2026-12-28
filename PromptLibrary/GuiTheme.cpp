// GuiTheme.cpp
#include "GuiTheme.h"

#include <cmath>
#include <dwmapi.h>

namespace tbpp {

namespace {

bool readRegDword(HKEY root, const wchar_t* subKey, const wchar_t* valueName, DWORD& out)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0;
    DWORD size = sizeof(DWORD);
    DWORD value = 0;
    bool ok = false;
    if (RegQueryValueExW(key, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
        type == REG_DWORD && size == sizeof(DWORD)) {
        out = value;
        ok = true;
    }
    RegCloseKey(key);
    return ok;
}

bool systemUsesLightTheme()
{
    DWORD v = 1;
    if (readRegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", v)) {
        return v != 0;
    }
    return true;
}

COLORREF systemAccent()
{
    DWORD v = 0;
    // AccentColor is stored as 0xAABBGGRR, which matches COLORREF's 0x00BBGGRR layout after masking.
    if (readRegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", v) && (v & 0x00FFFFFFu) != 0) {
        return static_cast<COLORREF>(v & 0x00FFFFFFu);
    }
    if (readRegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"ColorizationColor", v) && (v & 0x00FFFFFFu) != 0) {
        return static_cast<COLORREF>(v & 0x00FFFFFFu);
    }
    return GetSysColor(COLOR_HIGHLIGHT);
}

int clampChannel(double v)
{
    if (v < 0.0) v = 0.0;
    if (v > 255.0) v = 255.0;
    return static_cast<int>(v + 0.5);
}

} // namespace

COLORREF mixColor(COLORREF a, COLORREF b, double t)
{
    double r = GetRValue(a) * (1.0 - t) + GetRValue(b) * t;
    double g = GetGValue(a) * (1.0 - t) + GetGValue(b) * t;
    double bl = GetBValue(a) * (1.0 - t) + GetBValue(b) * t;
    return RGB(clampChannel(r), clampChannel(g), clampChannel(bl));
}

double colorLuminance(COLORREF c)
{
    auto lin = [](int channel) {
        double s = static_cast<double>(channel) / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(GetRValue(c)) + 0.7152 * lin(GetGValue(c)) + 0.0722 * lin(GetBValue(c));
}

ColorScheme loadColorScheme()
{
    ColorScheme s;
    HIGHCONTRASTW hc{sizeof(hc)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
        (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        s.highContrast = true;
        s.bg = s.panel = s.sidebar = s.statusBg = s.inputBg = s.codeBg = GetSysColor(COLOR_WINDOW);
        s.text = s.subText = s.border = s.codeText = s.danger = s.success = s.warning = GetSysColor(COLOR_WINDOWTEXT);
        s.accent = s.hover = s.selBg = GetSysColor(COLOR_HIGHLIGHT);
        s.onAccent = GetSysColor(COLOR_HIGHLIGHTTEXT);
        return s;
    }
    s.dark = !systemUsesLightTheme();
    wchar_t overrideMode[16]{};
    if (GetEnvironmentVariableW(L"TBPP_THEME", overrideMode, _countof(overrideMode)) < _countof(overrideMode)) {
        if (!_wcsicmp(overrideMode, L"light")) s.dark = false;
        if (!_wcsicmp(overrideMode, L"dark")) s.dark = true;
    }
    COLORREF accent = systemAccent();

    if (!s.dark) {
        s.bg = RGB(243, 243, 243);
        s.panel = RGB(255, 255, 255);
        s.sidebar = RGB(238, 240, 244);
        s.text = RGB(26, 26, 26);
        s.subText = RGB(93, 93, 93);
        s.border = RGB(225, 225, 225);
        s.hover = RGB(232, 232, 232);
        s.inputBg = RGB(255, 255, 255);
        s.statusBg = RGB(248, 248, 248);
        s.danger = RGB(196, 43, 28);
        s.success = RGB(15, 123, 15);
        s.warning = RGB(154, 103, 0);
        s.codeBg = RGB(241, 243, 246);
        s.codeText = RGB(31, 35, 40);
        // Keep the accent visible on light surfaces.
        while (colorLuminance(accent) > 0.18) accent = mixColor(accent, RGB(0, 0, 0), 0.10);
        s.accent = accent;
        s.onAccent = colorLuminance(accent) > 0.18 ? RGB(0, 0, 0) : RGB(255, 255, 255);
        s.selBg = mixColor(accent, RGB(255, 255, 255), 0.91);
    } else {
        s.bg = RGB(32, 32, 32);
        s.panel = RGB(43, 43, 43);
        s.sidebar = RGB(23, 27, 33);
        s.text = RGB(248, 248, 248);
        s.subText = RGB(193, 193, 193);
        s.border = RGB(61, 61, 61);
        s.hover = RGB(55, 55, 55);
        s.inputBg = RGB(46, 46, 46);
        s.statusBg = RGB(38, 38, 38);
        s.danger = RGB(255, 123, 106);
        s.success = RGB(107, 196, 116);
        s.warning = RGB(236, 178, 86);
        s.codeBg = RGB(38, 44, 54);
        s.codeText = RGB(230, 237, 243);
        // Lift dark accents so they remain legible on dark surfaces.
        if (colorLuminance(accent) < 0.35) accent = mixColor(accent, RGB(255, 255, 255), 0.48);
        s.accent = accent;
        s.onAccent = colorLuminance(accent) > 0.18 ? RGB(12, 12, 12) : RGB(255, 255, 255);
        s.selBg = mixColor(s.panel, accent, 0.14);
    }
    return s;
}

bool applyTitleBarTheme(HWND hwnd, bool dark)
{
    BOOL value = dark ? TRUE : FALSE;
    const DWORD kImmersiveDarkMode = 20;
    const DWORD kImmersiveDarkModeOld = 19;
    HRESULT hr = DwmSetWindowAttribute(hwnd, kImmersiveDarkMode, &value, sizeof(value));
    if (FAILED(hr)) {
        hr = DwmSetWindowAttribute(hwnd, kImmersiveDarkModeOld, &value, sizeof(value));
    }
    return SUCCEEDED(hr);
}

} // namespace tbpp

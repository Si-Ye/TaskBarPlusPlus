// GuiTheme.h - light/dark color scheme (system light mode + accent) and title bar theming.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace tbpp {

struct ColorScheme {
    bool dark = false;
    bool highContrast = false;
    COLORREF bg = 0;
    COLORREF panel = 0;
    COLORREF sidebar = 0;
    COLORREF text = 0;
    COLORREF subText = 0;
    COLORREF border = 0;
    COLORREF hover = 0;
    COLORREF inputBg = 0;
    COLORREF accent = 0;
    COLORREF onAccent = 0;
    COLORREF selBg = 0;
    COLORREF statusBg = 0;
    COLORREF danger = 0;
    COLORREF success = 0;
    COLORREF warning = 0;
    COLORREF codeBg = 0;
    COLORREF codeText = 0;
};

// Reads HKCU\...\Themes\Personalize (AppsUseLightTheme) and HKCU\...\DWM (AccentColor) to build
// an adaptive color scheme. Defaults to the light scheme when values are absent.
ColorScheme loadColorScheme();

// Linearly blends a and b; t = weight of b in [0, 1].
COLORREF mixColor(COLORREF a, COLORREF b, double t);
double colorLuminance(COLORREF c);

// Requests a dark/light title bar via DwmSetWindowAttribute (Win10 20H1+ / Win11),
// falling back to attribute 19 for older Win10 builds. Returns true when accepted.
bool applyTitleBarTheme(HWND hwnd, bool dark);

} // namespace tbpp

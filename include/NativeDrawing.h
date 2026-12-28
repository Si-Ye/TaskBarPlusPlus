#pragma once
#include <windows.h>
#include <algorithm>
#include <objidl.h>
namespace Gdiplus
{
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>
#include <string>

namespace tbpp
{

inline void fill(HDC dc, RECT r, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

inline Gdiplus::Color nativeColor(COLORREF color)
{
    return Gdiplus::Color(GetRValue(color), GetGValue(color), GetBValue(color));
}

inline void surface(HDC dc, RECT r, int radius, COLORREF bg, COLORREF border)
{
    int width = r.right - r.left, height = r.bottom - r.top;
    if (width < 2 || height < 2)
        return;
    if (radius == 0)
    {
        fill(dc, r, bg);
        return;
    }
    const int d = std::min<int>(2 * radius, std::min(width - 1, height - 1));
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath outline;
    outline.AddArc(r.left, r.top, d, d, 180, 90);
    outline.AddArc(r.right - d - 1, r.top, d, d, 270, 90);
    outline.AddArc(r.right - d - 1, r.bottom - d - 1, d, d, 0, 90);
    outline.AddArc(r.left, r.bottom - d - 1, d, d, 90, 90);
    outline.CloseFigure();
    Gdiplus::SolidBrush brush(nativeColor(bg));
    graphics.FillPath(&brush, &outline);
    Gdiplus::Pen pen(nativeColor(border));
    graphics.DrawPath(&pen, &outline);
}

inline void label(HDC dc, HFONT font, COLORREF color, const std::wstring &text, RECT r, UINT align = DT_LEFT)
{
    if (text.empty() || r.right <= r.left || r.bottom <= r.top)
        return;
    HGDIOBJ previous = SelectObject(dc, font);
    int oldMode = SetBkMode(dc, TRANSPARENT);
    COLORREF oldColor = SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &r,
              align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SetTextColor(dc, oldColor);
    SetBkMode(dc, oldMode);
    SelectObject(dc, previous);
}

inline std::wstring controlText(HWND control)
{
    if (!control)
        return {};
    int n = GetWindowTextLengthW(control);
    if (n <= 0)
        return {};
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    int used = GetWindowTextW(control, s.data(), n + 1);
    s.resize(used);
    return s;
}

// Memory DC keeps native control repaints atomic even while filtering a long list.
class PaintBuffer
{
    HDC target_, dc_;
    RECT rect_;
    HBITMAP bitmap_;
    HGDIOBJ old_;

  public:
    PaintBuffer(HDC target, RECT r) : target_(target), rect_(r)
    {
        dc_ = CreateCompatibleDC(target);
        bitmap_ = CreateCompatibleBitmap(target, r.right - r.left, r.bottom - r.top);
        old_ = SelectObject(dc_, bitmap_);
        SetWindowOrgEx(dc_, r.left, r.top, nullptr);
    }
    PaintBuffer(const PaintBuffer &) = delete;
    PaintBuffer &operator=(const PaintBuffer &) = delete;
    HDC dc() const { return dc_; }
    ~PaintBuffer()
    {
        const auto &r = rect_;
        BitBlt(target_, r.left, r.top, r.right - r.left, r.bottom - r.top, dc_, r.left, r.top, SRCCOPY);
        SelectObject(dc_, old_);
        DeleteObject(bitmap_);
        DeleteDC(dc_);
    }
};

} // namespace tbpp

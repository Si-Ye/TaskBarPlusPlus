#pragma once
#include "GuiTheme.h"
#include "../include/NativeDrawing.h"

namespace tbpp
{

struct PanelStyle
{
    ColorScheme color;
    int dpi = 96;
    HFONT body{}, strong{}, caption{}, detailFont{}, glyph{}, smallGlyph{}, largeGlyph{};
    HBRUSH background{}, input{}, panel{};
    int px(int x) const { return MulDiv(x, dpi, 96); }
    HFONT makeFont(int size, bool bold = false, bool symbol = false) const
    {
        LOGFONTW lf{};
        lf.lfHeight = -px(size);
        lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(lf.lfFaceName, symbol ? L"Segoe Fluent Icons" : L"Microsoft YaHei UI");
        return CreateFontIndirectW(&lf);
    }
    void clear()
    {
        for (auto font : {body, strong, caption, detailFont, glyph, smallGlyph, largeGlyph})
            if (font)
                DeleteObject(font);
        for (auto brush : {background, input, panel})
            if (brush)
                DeleteObject(brush);
    }
    ~PanelStyle() { clear(); }
    void load(int newDpi)
    {
        clear();
        dpi = newDpi > 0 ? newDpi : 96;
        color = loadColorScheme();
        body = makeFont(14);
        strong = makeFont(14, true);
        caption = makeFont(18, true);
        detailFont = makeFont(12);
        glyph = makeFont(16, false, true);
        smallGlyph = makeFont(12, false, true);
        largeGlyph = makeFont(36, false, true);
        background = CreateSolidBrush(color.bg);
        panel = CreateSolidBrush(color.panel);
        input = CreateSolidBrush(color.inputBg);
    }
};

} // namespace tbpp

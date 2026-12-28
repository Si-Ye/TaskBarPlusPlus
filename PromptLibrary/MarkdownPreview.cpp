// MarkdownPreview.cpp - plain-text Markdown renderer backed by a RichEdit 4.1 (Msftedit) control.
#include "MarkdownPreview.h"

#include <richedit.h>

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <string>
#include <vector>

#ifndef EM_SETBKGNDCOLOR
#define EM_SETBKGNDCOLOR (WM_USER + 67)
#endif
#ifndef EM_AUTOURLDETECT
#define EM_AUTOURLDETECT (WM_USER + 91)
#endif

namespace tbpp {

namespace {

struct InlineRun {
    std::wstring text;
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool code = false;
    bool link = false;
};

struct CharSpan {
    long cp = 0;
    int len = 0;
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool code = false;
    bool link = false;
    int headingLevel = 0;
    bool quote = false;
};

enum class BlockKind { Paragraph, Bullet, Numbered, Quote, Code, Heading, Hr };

struct ParaSpan {
    long cp = 0;
    int len = 0;
    BlockKind kind = BlockKind::Paragraph;
    int level = 0;
    int indent = 0;
};

std::wstring trimWs(const std::wstring& s)
{
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::wstring& s, const wchar_t* prefix)
{
    size_t n = wcslen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

bool isAsciiAlnum(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9');
}

bool isAsciiPunct(wchar_t c)
{
    return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126);
}

int headingLevel(const std::wstring& s, std::wstring& content)
{
    size_t i = 0;
    while (i < s.size() && i < 6 && s[i] == L'#') ++i;
    if (i == 0) return 0;
    if (i < s.size() && s[i] != L' ' && s[i] != L'\t') return 0;
    size_t start = i;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'\t')) ++start;
    content = trimWs(s.substr(start));
    if (content.empty()) return 0;
    // Strip an optional closing sequence of hashes ("## Title ##").
    size_t end = content.size();
    size_t h = end;
    while (h > 0 && content[h - 1] == L'#') --h;
    if (h < end && (h == 0 || content[h - 1] == L' ')) {
        content = trimWs(content.substr(0, h));
        if (content.empty()) return 0;
    }
    return static_cast<int>(i);
}

bool isHrLine(const std::wstring& s)
{
    wchar_t ch = 0;
    int count = 0;
    for (wchar_t c : s) {
        if (c == L' ' || c == L'\t') continue;
        if (c == L'-' || c == L'*' || c == L'_') {
            if (ch == 0) ch = c;
            if (c != ch) return false;
            ++count;
        } else {
            return false;
        }
    }
    return count >= 3;
}

std::vector<InlineRun> parseInline(const std::wstring& t)
{
    std::vector<InlineRun> out;
    bool bold = false, italic = false, strike = false, link = false;

    auto emit = [&](const std::wstring& s, bool code) {
        if (s.empty()) return;
        if (!out.empty() && out.back().bold == bold && out.back().italic == italic && out.back().strike == strike &&
            out.back().code == code && out.back().link == link) {
            out.back().text += s;
            return;
        }
        InlineRun r;
        r.text = s;
        r.bold = bold;
        r.italic = italic;
        r.strike = strike;
        r.code = code;
        r.link = link;
        out.push_back(std::move(r));
    };
    auto emitChar = [&](wchar_t c) {
        std::wstring one(1, c);
        emit(one, false);
    };

    const size_t n = t.size();
    size_t i = 0;
    while (i < n) {
        const wchar_t c = t[i];
        if (c == L'\\' && i + 1 < n && isAsciiPunct(t[i + 1])) {
            emitChar(t[i + 1]);
            i += 2;
            continue;
        }
        if (c == L'`') {
            size_t j = i + 1;
            bool found = false;
            while (j < n) {
                if (t[j] == L'`') { found = true; break; }
                ++j;
            }
            if (found) {
                emit(t.substr(i + 1, j - (i + 1)), true);
                i = j + 1;
                continue;
            }
            emitChar(L'`');
            ++i;
            continue;
        }
        if (c == L'!' && i + 1 < n && t[i + 1] == L'[') {
            size_t closeB = t.find(L']', i + 2);
            if (closeB != std::wstring::npos && closeB + 1 < n && t[closeB + 1] == L'(') {
                size_t closeP = t.find(L')', closeB + 2);
                if (closeP != std::wstring::npos) {
                    std::wstring alt = t.substr(i + 2, closeB - (i + 2));
                    bool saved = link;
                    link = true;
                    emit(L"[图片：" + alt + L"]", false);
                    link = saved;
                    i = closeP + 1;
                    continue;
                }
            }
        }
        if (c == L'[') {
            size_t closeB = t.find(L']', i + 1);
            if (closeB != std::wstring::npos && closeB + 1 < n && t[closeB + 1] == L'(') {
                size_t closeP = t.find(L')', closeB + 2);
                if (closeP != std::wstring::npos && closeP > closeB + 2) {
                    std::wstring label = t.substr(i + 1, closeB - (i + 1));
                    std::wstring url = t.substr(closeB + 2, closeP - (closeB + 2));
                    if (label.empty()) label = url;
                    bool saved = link;
                    link = false;
                    emit(label, false);
                    link = true;
                    emit(L" (" + url + L")", false);
                    link = saved;
                    i = closeP + 1;
                    continue;
                }
            }
        }
        if (c == L'~' && i + 1 < n && t[i + 1] == L'~') {
            if (!strike && t.find(L"~~", i + 2) != std::wstring::npos) {
                strike = true;
                i += 2;
                continue;
            }
            if (strike) {
                strike = false;
                i += 2;
                continue;
            }
            emitChar(L'~');
            ++i;
            continue;
        }
        if (c == L'*' && i + 1 < n && t[i + 1] == L'*') {
            if (!bold && t.find(L"**", i + 2) != std::wstring::npos) {
                bold = true;
                i += 2;
                continue;
            }
            if (bold) {
                bold = false;
                i += 2;
                continue;
            }
            emitChar(L'*');
            ++i;
            continue;
        }
        if (c == L'_' && i + 1 < n && t[i + 1] == L'_') {
            if (!bold && t.find(L"__", i + 2) != std::wstring::npos) {
                bold = true;
                i += 2;
                continue;
            }
            if (bold) {
                bold = false;
                i += 2;
                continue;
            }
            emitChar(L'_');
            ++i;
            continue;
        }
        if (c == L'*') {
            if (!italic && t.find(L'*', i + 1) != std::wstring::npos) {
                italic = true;
                ++i;
                continue;
            }
            if (italic) {
                italic = false;
                ++i;
                continue;
            }
            emitChar(L'*');
            ++i;
            continue;
        }
        if (c == L'_') {
            bool prevOk = (i == 0) || !isAsciiAlnum(t[i - 1]);
            if (!italic) {
                if (prevOk && i + 1 < n && t[i + 1] != L' ' && t.find(L'_', i + 1) != std::wstring::npos) {
                    italic = true;
                    ++i;
                    continue;
                }
            } else {
                bool nextOk = (i + 1 >= n) || !isAsciiAlnum(t[i + 1]);
                if (nextOk) {
                    italic = false;
                    ++i;
                    continue;
                }
            }
            emitChar(L'_');
            ++i;
            continue;
        }
        emitChar(c);
        ++i;
    }
    return out;
}

uint32_t nextCodePoint(const std::wstring& s, size_t& i)
{
    wchar_t c = s[i++];
    if (c >= 0xD800 && c <= 0xDBFF && i < s.size()) {
        wchar_t c2 = s[i];
        if (c2 >= 0xDC00 && c2 <= 0xDFFF) {
            ++i;
            return 0x10000u + ((static_cast<uint32_t>(c - 0xD800) << 10) | static_cast<uint32_t>(c2 - 0xDC00));
        }
    }
    return static_cast<uint32_t>(c);
}

enum class FontClass { Latin, Cjk, Emoji, Symbol };

FontClass classify(uint32_t cp)
{
    if (cp >= 0x1F000u && cp <= 0x1FAFFu) return FontClass::Emoji;              // emoji blocks
    if (cp >= 0x2600u && cp <= 0x27BFu) return FontClass::Emoji;               // misc symbols + dingbats
    if (cp == 0x2B50u || cp == 0x2B55u || cp == 0x2934u || cp == 0x2935u) return FontClass::Emoji;
    if (cp >= 0xFE00u && cp <= 0xFE0Fu) return FontClass::Emoji;               // variation selectors
    if (cp == 0x200Du || cp == 0x20E3u) return FontClass::Emoji;               // ZWJ, combining keycap
    if (cp >= 0x2190u && cp <= 0x25FFu) return FontClass::Symbol;              // arrows, math, box drawing
    if (cp >= 0x2E80u) return FontClass::Cjk;                                  // CJK, kana, hangul, fullwidth, ext B
    return FontClass::Latin;
}

const wchar_t* faceFor(FontClass fc, bool code)
{
    if (fc == FontClass::Emoji) return L"Segoe UI Emoji";
    if (fc == FontClass::Symbol) return L"Segoe UI Symbol";
    if (fc == FontClass::Cjk) return L"Microsoft YaHei UI";
    return code ? L"Consolas" : L"Segoe UI";
}

void setSelection(HWND hRich, long cpMin, long cpMax)
{
    CHARRANGE cr{cpMin, cpMax};
    SendMessageW(hRich, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));
}

void applyChunk(HWND hRich, long cpMin, long cpMax, const CharSpan& cs, FontClass fc, const ColorScheme& s)
{
    if (cpMax <= cpMin) return;
    setSelection(hRich, cpMin, cpMax);
    CHARFORMAT2W cf;
    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_BOLD | CFM_ITALIC | CFM_STRIKEOUT | CFM_COLOR | CFM_BACKCOLOR | CFM_CHARSET;
    const bool heading = cs.headingLevel > 0;
    long height = 210;
    if (heading) {
        switch (cs.headingLevel) {
            case 1: height = 400; break;
            case 2: height = 320; break;
            case 3: height = 270; break;
            case 4: height = 240; break;
            case 5: height = 220; break;
            default: height = 210; break;
        }
    } else if (cs.code) {
        height = 200;
    }
    DWORD effects = 0;
    if (cs.bold || heading) effects |= CFE_BOLD;
    if (cs.italic) effects |= CFE_ITALIC;
    if (cs.strike) effects |= CFE_STRIKEOUT;
    COLORREF color = s.text;
    if (cs.code) color = s.codeText;
    else if (cs.link) color = s.accent;
    else if (cs.quote) color = s.subText;
    const COLORREF back = cs.code ? s.codeBg : s.inputBg;
    cf.dwEffects = effects;
    cf.yHeight = height;
    cf.crTextColor = color;
    cf.crBackColor = back;
    cf.bCharSet = DEFAULT_CHARSET;
    wcsncpy_s(cf.szFaceName, faceFor(fc, cs.code), _TRUNCATE);
    SendMessageW(hRich, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
}

void applySpanFormats(HWND hRich, const std::wstring& full, const CharSpan& cs, const ColorScheme& s)
{
    long pos = cs.cp;
    const long end = cs.cp + cs.len;
    if (end <= pos) return;
    while (pos < end) {
        const long chunkStart = pos;
        FontClass fc = FontClass::Latin;
        bool first = true;
        size_t cursor = static_cast<size_t>(pos);
        const size_t limit = static_cast<size_t>(end);
        while (cursor < limit) {
            const size_t at = cursor;
            const uint32_t cp = nextCodePoint(full, cursor);
            if (cursor == at) cursor = at + 1;
            const FontClass c = classify(cp);
            if (first) {
                fc = c;
                first = false;
            } else if (c != fc) {
                cursor = at;
                break;
            }
        }
        const long chunkEnd = std::min<long>(end, static_cast<long>(cursor));
        applyChunk(hRich, chunkStart, chunkEnd, cs, fc, s);
        pos = chunkEnd > chunkStart ? chunkEnd : chunkEnd + 1;
    }
}

void applyPara(HWND hRich, long cpMin, long cpMax, const ParaSpan& p)
{
    setSelection(hRich, cpMin, cpMax);
    PARAFORMAT2 pf;
    ZeroMemory(&pf, sizeof(pf));
    pf.cbSize = sizeof(pf);
    long before = 0, after = 90, left = 0, right = 0, offset = 0;
    switch (p.kind) {
        case BlockKind::Bullet:
        case BlockKind::Numbered:
            left = 240 * (p.indent + 1);
            offset = -240;
            after = 70;
            break;
        case BlockKind::Quote:
            left = 240;
            right = 240;
            after = 60;
            break;
        case BlockKind::Code:
            left = 180;
            right = 180;
            before = 0;
            after = 0;
            break;
        case BlockKind::Heading:
            if (p.level <= 1) { before = 200; after = 100; }
            else if (p.level == 2) { before = 160; after = 80; }
            else { before = 120; after = 60; }
            break;
        case BlockKind::Hr:
            before = 80;
            after = 120;
            break;
        default:
            before = 0;
            after = 90;
            break;
    }
    pf.dwMask = PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_STARTINDENT | PFM_RIGHTINDENT | PFM_OFFSET;
    pf.dySpaceBefore = before;
    pf.dySpaceAfter = after;
    pf.dxStartIndent = left;
    pf.dxRightIndent = right;
    pf.dxOffset = offset;
    SendMessageW(hRich, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&pf));
}

} // namespace

bool ensureRichEditLoaded()
{
    static bool tried = false;
    static bool ok = false;
    if (!tried) {
        tried = true;
        HMODULE mod = LoadLibraryW(L"Msftedit.dll");
        ok = mod != nullptr;
    }
    return ok;
}

const wchar_t* richEditWindowClass()
{
    return ensureRichEditLoaded() ? L"RICHEDIT50W" : nullptr;
}

void renderMarkdownPreview(HWND hRich, const std::wstring& markdown, const ColorScheme& scheme, int dpi)
{
    if (!hRich) return;
    SendMessageW(hRich, EM_SETREADONLY, FALSE, 0);
    SendMessageW(hRich, EM_AUTOURLDETECT, FALSE, 0);

    const bool truncated = markdown.size() > kMarkdownPreviewLimit;
    std::wstring md = truncated ? markdown.substr(0, kMarkdownPreviewLimit) : markdown;
    if (truncated && !md.empty()) {
        wchar_t last = md.back();
        if (last >= 0xD800 && last <= 0xDBFF) md.pop_back();
    }

    // Normalize line endings, expand tabs, neutralize control characters.
    std::wstring src;
    src.reserve(md.size() + 16);
    for (size_t i = 0; i < md.size(); ++i) {
        wchar_t c = md[i];
        if (c == L'\r') {
            if (i + 1 < md.size() && md[i + 1] == L'\n') ++i;
            src += L'\n';
        } else if (c == L'\t') {
            src += L"    ";
        } else if (c == L'\n') {
            src += L'\n';
        } else if (c < 0x20 || c == 0x7F) {
            src += L' ';
        } else {
            src += c;
        }
    }

    std::vector<std::wstring> lines;
    {
        std::wstring cur;
        for (wchar_t c : src) {
            if (c == L'\n') {
                lines.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) lines.push_back(cur);
    }

    std::wstring full;
    std::vector<CharSpan> cspans;
    std::vector<ParaSpan> pspans;
    full.reserve(src.size() + 64);

    auto appendPara = [&](const std::vector<InlineRun>& runs, BlockKind kind, int level, int indent, bool quote) {
        const long startCp = static_cast<long>(full.size());
        for (const auto& r : runs) {
            if (r.text.empty()) continue;
            const long cp = static_cast<long>(full.size());
            full += r.text;
            CharSpan cs;
            cs.cp = cp;
            cs.len = static_cast<int>(r.text.size());
            cs.bold = r.bold;
            cs.italic = r.italic;
            cs.strike = r.strike;
            cs.code = r.code;
            cs.link = r.link;
            cs.headingLevel = level;
            cs.quote = quote;
            if (!cspans.empty() && cspans.back().cp + cspans.back().len == cs.cp &&
                cspans.back().bold == cs.bold && cspans.back().italic == cs.italic &&
                cspans.back().strike == cs.strike && cspans.back().code == cs.code &&
                cspans.back().link == cs.link && cspans.back().headingLevel == cs.headingLevel &&
                cspans.back().quote == cs.quote) {
                cspans.back().len += cs.len;
            } else {
                cspans.push_back(cs);
            }
        }
        const long endCp = static_cast<long>(full.size());
        ParaSpan ps;
        ps.cp = startCp;
        ps.len = static_cast<int>(endCp - startCp);
        ps.kind = kind;
        ps.level = level;
        ps.indent = indent;
        pspans.push_back(ps);
        full += L'\r';
        if (!cspans.empty() && cspans.back().cp + cspans.back().len == endCp) {
            cspans.back().len += 1; // include the paragraph mark so its background matches
        }
    };

    bool inFence = false;
    bool prevOrdered = false;
    int orderedCounter = 0;

    for (const std::wstring& line : lines) {
        const std::wstring trimmed = trimWs(line);
        if (startsWith(trimmed, L"```") || startsWith(trimmed, L"~~~")) {
            inFence = !inFence;
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }
        if (inFence) {
            InlineRun r;
            r.text = line;
            r.code = true;
            appendPara(std::vector<InlineRun>{r}, BlockKind::Code, 0, 0, false);
            continue;
        }
        if (trimmed.empty()) {
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }
        std::wstring hcontent;
        const int hl = headingLevel(trimmed, hcontent);
        if (hl > 0) {
            appendPara(parseInline(hcontent), BlockKind::Heading, hl, 0, false);
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }
        if (isHrLine(trimmed)) {
            InlineRun r;
            r.text = L"────────────────────────────────";
            appendPara(std::vector<InlineRun>{r}, BlockKind::Hr, 0, 0, true);
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }
        if (trimmed[0] == L'>') {
            size_t p = 0;
            while (p < trimmed.size() && trimmed[p] == L'>') ++p;
            if (p < trimmed.size() && trimmed[p] == L' ') ++p;
            std::wstring q = trimmed.substr(p);
            appendPara(parseInline(q), BlockKind::Quote, 0, 0, true);
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }

        size_t lead = 0;
        while (lead < line.size() && line[lead] == L' ') ++lead;
        const int indent = lead >= 4 ? 2 : (lead >= 2 ? 1 : 0);

        bool isBullet = false;
        if (trimmed.size() >= 2 && (trimmed[0] == L'-' || trimmed[0] == L'*' || trimmed[0] == L'+') && trimmed[1] == L' ') {
            isBullet = true;
        }
        size_t digitEnd = 0;
        bool isOrdered = false;
        if (!isBullet) {
            while (digitEnd < trimmed.size() && trimmed[digitEnd] >= L'0' && trimmed[digitEnd] <= L'9') ++digitEnd;
            if (digitEnd > 0 && digitEnd <= 9 && digitEnd + 1 < trimmed.size() &&
                (trimmed[digitEnd] == L'.' || trimmed[digitEnd] == L')') && trimmed[digitEnd + 1] == L' ') {
                isOrdered = true;
            }
        }
        if (isBullet) {
            const std::wstring rest = trimmed.substr(2);
            std::vector<InlineRun> runs = parseInline(rest);
            InlineRun prefix;
            prefix.text = indent > 0 ? L"◦  " : L"•  ";
            runs.insert(runs.begin(), prefix);
            appendPara(runs, BlockKind::Bullet, 0, indent, false);
            prevOrdered = false;
            orderedCounter = 0;
            continue;
        }
        if (isOrdered) {
            const int number = _wtoi(trimmed.substr(0, digitEnd).c_str());
            const std::wstring rest = trimmed.substr(digitEnd + 2);
            if (prevOrdered && orderedCounter > 0) ++orderedCounter;
            else orderedCounter = number > 0 ? number : 1;
            std::vector<InlineRun> runs = parseInline(rest);
            InlineRun prefix;
            prefix.text = std::to_wstring(orderedCounter) + L".  ";
            runs.insert(runs.begin(), prefix);
            appendPara(runs, BlockKind::Numbered, 0, indent, false);
            prevOrdered = true;
            continue;
        }
        prevOrdered = false;
        orderedCounter = 0;
        appendPara(parseInline(trimWs(line)), BlockKind::Paragraph, 0, 0, false);
    }

    if (truncated) {
        InlineRun r;
        r.text = L"…… 预览已截断，仅显示前 200000 个字符 ……";
        r.italic = true;
        appendPara(std::vector<InlineRun>{r}, BlockKind::Paragraph, 0, 0, true);
    }
    if (pspans.empty()) {
        InlineRun r;
        r.text = L"（没有可预览的内容）";
        r.italic = true;
        appendPara(std::vector<InlineRun>{r}, BlockKind::Paragraph, 0, 0, true);
    }

    SetWindowTextW(hRich, L"");
    SendMessageW(hRich, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(full.c_str()));
    SendMessageW(hRich, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(scheme.inputBg));

    // Base character format for every character (including paragraph marks with no explicit span).
    SendMessageW(hRich, EM_SETSEL, 0, -1);
    {
        CHARFORMAT2W cf;
        ZeroMemory(&cf, sizeof(cf));
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_FACE | CFM_SIZE | CFM_BOLD | CFM_ITALIC | CFM_STRIKEOUT | CFM_COLOR | CFM_BACKCOLOR | CFM_CHARSET;
        cf.dwEffects = 0;
        cf.yHeight = 210;
        cf.crTextColor = scheme.text;
        cf.crBackColor = scheme.inputBg;
        cf.bCharSet = DEFAULT_CHARSET;
        wcscpy_s(cf.szFaceName, L"Segoe UI");
        SendMessageW(hRich, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
    }

    for (const auto& cs : cspans) {
        applySpanFormats(hRich, full, cs, scheme);
    }
    for (const auto& ps : pspans) {
        long cpEnd = ps.cp + ps.len;
        if (cpEnd < static_cast<long>(full.size()) && full[static_cast<size_t>(cpEnd)] == L'\r') cpEnd += 1;
        applyPara(hRich, ps.cp, cpEnd, ps);
    }

    const int margin = MulDiv(10, dpi, 96);
    SendMessageW(hRich, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
    SendMessageW(hRich, EM_SETSEL, 0, 0);
    SendMessageW(hRich, EM_SETREADONLY, TRUE, 0);
    InvalidateRect(hRich, nullptr, TRUE);
}

} // namespace tbpp

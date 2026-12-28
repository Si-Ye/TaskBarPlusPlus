// Template.cpp
#include "Template.h"
#include "TextUtil.h"

#include <cstdio>

namespace tbpp {

std::wstring formatDate(const SYSTEMTIME& st)
{
    wchar_t buf[32];
    swprintf_s(buf, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return std::wstring(buf);
}

std::wstring formatTime(const SYSTEMTIME& st)
{
    wchar_t buf[32];
    swprintf_s(buf, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    return std::wstring(buf);
}

std::wstring formatDateTime(const SYSTEMTIME& st)
{
    wchar_t buf[64];
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::wstring(buf);
}

namespace {

bool isIdentChar(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_';
}

// Extracts a variable name from the inside of {{ ... }}. Returns false when the
// inside is not a simple identifier (possibly space-padded).
bool parseVarName(const std::wstring& inner, std::wstring& name)
{
    size_t a = 0, b = inner.size();
    while (a < b && (inner[a] == L' ' || inner[a] == L'\t')) ++a;
    while (b > a && (inner[b - 1] == L' ' || inner[b - 1] == L'\t')) --b;
    if (a == b) return false;
    if (b - a > 32) return false;
    for (size_t i = a; i < b; ++i) {
        if (!isIdentChar(inner[i])) return false;
    }
    name = toLowerAscii(inner.substr(a, b - a));
    return true;
}

} // namespace

std::wstring renderTemplate(const std::wstring& tpl, const TemplateContext& ctx, bool* tooLong)
{
    if (tooLong) *tooLong = false;
    auto oversized = [&] {
        if (tooLong) *tooLong = true;
        return std::wstring();
    };
    if (tpl.size() > kMaxRenderedChars) return oversized();
    std::wstring out;
    out.reserve(tpl.size() + 32);
    const size_t n = tpl.size();
    size_t i = 0, nextClose = std::wstring::npos;
    bool noMoreClosings = false;
    while (i < n) {
        if (out.size() > kMaxRenderedChars) return oversized();
        wchar_t c = tpl[i];
        if (c == L'\\') {
            if (i + 3 < n && tpl[i + 1] == L'\\' && tpl[i + 2] == L'{' && tpl[i + 3] == L'{') {
                out.push_back(L'\\');
                i += 2;
                continue;
            }
            if (i + 2 < n && tpl[i + 1] == L'{' && tpl[i + 2] == L'{') {
                out += L"{{";
                i += 3;
                continue;
            }
            out.push_back(L'\\');
            ++i;
            continue;
        }
        if (c == L'{' && i + 1 < n && tpl[i + 1] == L'{') {
            if (!noMoreClosings && (nextClose == std::wstring::npos || nextClose < i + 2)) {
                nextClose = tpl.find(L"}}", i + 2);
                noMoreClosings = nextClose == std::wstring::npos;
            }
            const size_t close = nextClose;
            if (close == std::wstring::npos || close - (i + 2) > 128) {
                out += L"{{";
                i += 2;
                continue;
            }
            std::wstring inner = tpl.substr(i + 2, close - (i + 2));
            std::wstring name;
            if (!parseVarName(inner, name)) {
                out += L"{{";
                i += 2;
                continue;
            }
            std::wstring literal = tpl.substr(i, close + 2 - i);
            if (name == L"date") {
                out += formatDate(ctx.now);
            } else if (name == L"time") {
                out += formatTime(ctx.now);
            } else if (name == L"datetime") {
                out += formatDateTime(ctx.now);
            } else if (name == L"selection") {
                if (ctx.hasSelection) {
                    if (ctx.selection.size() > kMaxRenderedChars - out.size()) return oversized();
                    out += ctx.selection;
                }
            } else {
                out += literal; // unknown variable: keep verbatim
            }
            i = close + 2;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    if (out.size() > kMaxRenderedChars) return oversized();
    return out;
}

} // namespace tbpp

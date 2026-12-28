// TextUtil.cpp
#include "TextUtil.h"

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <cstdio>

namespace tbpp {

static bool isHighSurrogate(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
static bool isLowSurrogate(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

std::string wideToUtf8(const std::wstring& s)
{
    // Sanitize lone surrogates to U+FFFD so conversion never fails.
    std::wstring clean;
    clean.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (isHighSurrogate(c)) {
            if (i + 1 < s.size() && isLowSurrogate(s[i + 1])) {
                clean.push_back(c);
                clean.push_back(s[i + 1]);
                ++i;
            } else {
                clean.push_back(static_cast<wchar_t>(0xFFFD));
            }
        } else if (isLowSurrogate(c)) {
            clean.push_back(static_cast<wchar_t>(0xFFFD));
        } else {
            clean.push_back(c);
        }
    }
    if (clean.empty()) return std::string();
    int need = WideCharToMultiByte(CP_UTF8, 0, clean.data(), static_cast<int>(clean.size()), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return std::string();
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, clean.data(), static_cast<int>(clean.size()), &out[0], need, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (need > 0) {
        std::wstring out(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), &out[0], need);
        return out;
    }
    // Fallback: best-effort decode, replacing invalid sequences with U+FFFD.
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char b = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        unsigned int cp = 0;
        if (b < 0x80) { len = 1; cp = b; }
        else if ((b & 0xE0) == 0xC0) { len = 2; cp = b & 0x1F; }
        else if ((b & 0xF0) == 0xE0) { len = 3; cp = b & 0x0F; }
        else if ((b & 0xF8) == 0xF0) { len = 4; cp = b & 0x07; }
        bool ok = len > 0 && i + len <= s.size();
        if (ok && len >= 2) {
            for (size_t k = 1; k < len; ++k) {
                unsigned char cb = static_cast<unsigned char>(s[i + k]);
                if ((cb & 0xC0) != 0x80) { ok = false; break; }
                cp = (cp << 6) | (cb & 0x3F);
            }
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) ok = false;
            if (len == 2 && cp < 0x80) ok = false;
            if (len == 3 && cp < 0x800) ok = false;
            if (len == 4 && cp < 0x10000) ok = false;
        }
        if (!ok) {
            out.push_back(static_cast<wchar_t>(0xFFFD));
            ++i;
            continue;
        }
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
        i += len;
    }
    return out;
}

bool wideToUtf8Strict(const std::wstring& s, std::string& out)
{
    out.clear();
    if (s.empty()) return true;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (isHighSurrogate(c)) {
            if (i + 1 >= s.size() || !isLowSurrogate(s[i + 1])) return false;
            ++i;
        } else if (isLowSurrogate(c)) {
            return false;
        }
    }
    int need = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return false;
    out.resize(static_cast<size_t>(need));
    int got = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), &out[0], need, nullptr, nullptr);
    if (got <= 0) { out.clear(); return false; }
    return true;
}

bool utf8ToWideStrict(const std::string& s, std::wstring& out)
{
    out.clear();
    if (s.empty()) return true;
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (need <= 0) return false;
    out.resize(static_cast<size_t>(need));
    int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), &out[0], need);
    if (got <= 0) { out.clear(); return false; }
    return true;
}

bool isSpaceChar(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000 || c == 0x000B || c == 0x000C || c == 0x00A0 || c == 0xFEFF;
}

std::wstring trimWs(const std::wstring& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isSpaceChar(s[a])) ++a;
    while (b > a && isSpaceChar(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring toLowerAscii(std::wstring s)
{
    for (auto& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

bool iequalsAscii(const std::wstring& a, const std::wstring& b)
{
    return toLowerAscii(a) == toLowerAscii(b);
}

bool containsNul(const std::wstring& s)
{
    return s.find(L'\0') != std::wstring::npos;
}

bool containsControl(const std::wstring& s)
{
    for (wchar_t c : s) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

std::vector<std::wstring> splitWhitespace(const std::wstring& s)
{
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : s) {
        if (isSpaceChar(c)) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::vector<std::wstring> splitTags(const std::wstring& s)
{
    auto separator = [](wchar_t c) {
        return c == L',' || c == L'，' || c == L';' || c == L'；' || c == L'、';
    };
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t first = start;
        while (first < s.size() && isSpaceChar(s[first])) ++first;
        // A complete quoted field is CSV-style: embedded quotes are doubled.
        // Unquoted legacy fields (including literal quotes) keep their old meaning.
        if (first < s.size() && s[first] == L'"') {
            std::wstring decoded;
            size_t p = first + 1;
            bool complete = false;
            while (p < s.size()) {
                if (s[p] != L'"') { decoded.push_back(s[p++]); continue; }
                if (p + 1 < s.size() && s[p + 1] == L'"') {
                    decoded.push_back(L'"'); p += 2; continue;
                }
                ++p;
                while (p < s.size() && isSpaceChar(s[p])) ++p;
                complete = p == s.size() || separator(s[p]);
                break;
            }
            if (complete) {
                out.push_back(std::move(decoded));
                if (p == s.size()) break;
                start = p + 1;
                continue;
            }
        }
        size_t end = start;
        while (end < s.size() && !separator(s[end])) ++end;
        out.push_back(s.substr(first, end - first));
        if (end == s.size()) break;
        start = end + 1;
    }
    return out;
}

std::wstring joinTags(const std::vector<std::wstring>& tags)
{
    std::wstring out;
    for (size_t i = 0; i < tags.size(); ++i) {
        if (i) out += L", ";
        const auto& tag = tags[i];
        bool quoted = tag.find_first_of(L",，;；、\"") != std::wstring::npos;
        if (!tag.empty() && (isSpaceChar(tag.front()) || isSpaceChar(tag.back()))) quoted = true;
        if (!quoted) { out += tag; continue; }
        out.push_back(L'"');
        for (wchar_t c : tag) {
            out.push_back(c);
            if (c == L'"') out.push_back(L'"');
        }
        out.push_back(L'"');
    }
    return out;
}

std::vector<std::wstring> normalizeTags(const std::vector<std::wstring>& raw, std::wstring* err)
{
    std::vector<std::wstring> out;
    for (const auto& r : raw) {
        std::wstring t = trimWs(r);
        if (t.empty()) continue;
        if (containsNul(t) || containsControl(t)) {
            if (err) *err = L"标签包含无效字符";
            return {};
        }
        if (t.size() > kMaxTagUnits) {
            if (err) *err = L"标签过长（最多 40 个字符）";
            return {};
        }
        std::wstring low = toLowerAscii(t);
        bool dup = false;
        for (const auto& e : out) {
            if (toLowerAscii(e) == low) { dup = true; break; }
        }
        if (!dup) out.push_back(t);
    }
    if (out.size() > kMaxTagsPerPrompt) {
        if (err) *err = L"标签过多（最多 20 个）";
        return {};
    }
    return out;
}

std::wstring normalizeCategory(const std::wstring& raw, std::wstring* err)
{
    std::wstring c = trimWs(raw);
    if (containsNul(c) || containsControl(c)) {
        if (err) *err = L"分类包含无效字符";
        return {};
    }
    if (c.size() > kMaxCategoryUnits) {
        if (err) *err = L"分类过长（最多 60 个字符）";
        return {};
    }
    return c;
}

std::wstring truncateUnits(const std::wstring& s, size_t maxUnits)
{
    if (s.size() <= maxUnits) return s;
    size_t n = maxUnits;
    // Do not cut a surrogate pair in half.
    if (n > 0 && isHighSurrogate(s[n - 1])) --n;
    return s.substr(0, n);
}

std::wstring firstLineTitle(const std::wstring& content, size_t maxUnits)
{
    size_t start = 0;
    while (start < content.size()) {
        size_t end = content.find(L'\n', start);
        if (end == std::wstring::npos) end = content.size();
        std::wstring line = content.substr(start, end - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        line = trimWs(line);
        if (!line.empty()) {
            // Collapse internal whitespace runs into single spaces.
            std::wstring collapsed;
            bool inWs = false;
            for (wchar_t c : line) {
                if (isSpaceChar(c)) {
                    if (!inWs) { collapsed.push_back(L' '); inWs = true; }
                } else {
                    collapsed.push_back(c);
                    inWs = false;
                }
            }
            if (collapsed.size() > maxUnits) {
                std::wstring r = truncateUnits(collapsed, maxUnits > 1 ? maxUnits - 1 : maxUnits);
                r += L"…";
                return r;
            }
            return collapsed;
        }
        start = end + 1;
    }
    return std::wstring();
}

bool normalizePromptFields(
    std::wstring& title,
    const std::wstring& content,
    std::wstring& category,
    std::vector<std::wstring>& tags,
    std::wstring& sourceApp,
    bool deriveTitle,
    std::wstring* err)
{
    auto fail = [&](const wchar_t* msg) {
        if (err) *err = msg;
        return false;
    };
    if (containsNul(title) || containsNul(content) || containsNul(category) || containsNul(sourceApp))
        return fail(L"文本包含无效的空字符");
    title = trimWs(title);
    if (title.empty() && deriveTitle) title = firstLineTitle(content);
    if (title.empty()) return fail(L"标题不能为空");
    if (title.size() > kMaxTitleUnits) return fail(L"标题过长（最多 200 个字符）");
    if (content.empty() || trimWs(content).empty()) return fail(L"内容不能为空");
    if (content.size() > kMaxContentUnits) return fail(L"内容过长（最多 1000000 个字符）");
    std::wstring catErr;
    category = normalizeCategory(category, &catErr);
    if (!catErr.empty()) return fail(catErr.c_str());
    std::wstring tagErr;
    tags = normalizeTags(tags, &tagErr);
    if (!tagErr.empty()) return fail(tagErr.c_str());
    sourceApp = trimWs(sourceApp);
    if (containsControl(sourceApp)) return fail(L"来源应用名称包含控制字符");
    if (sourceApp.size() > kMaxSourceAppUnits) sourceApp = truncateUnits(sourceApp, kMaxSourceAppUnits);
    return true;
}

std::wstring escapeLikePattern(const std::wstring& s)
{
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'\\' || c == L'%' || c == L'_') out.push_back(L'\\');
        out.push_back(c);
    }
    return out;
}

std::wstring replaceNewlinesForPreview(const std::wstring& s)
{
    std::wstring out = s;
    std::replace(out.begin(), out.end(), L'\r', L' ');
    std::replace(out.begin(), out.end(), L'\n', L' ');
    return out;
}

std::wstring formatLocalTime(int64_t unixMs, const wchar_t* fmt)
{
    time_t t = static_cast<time_t>(unixMs / 1000);
    struct tm tmv;
    localtime_s(&tmv, &t);
    wchar_t buf[128];
    if (wcsftime(buf, 128, fmt, &tmv) == 0) return std::wstring();
    return std::wstring(buf);
}

std::wstring formatFileStamp(const SYSTEMTIME& st)
{
    wchar_t buf[32];
    swprintf_s(buf, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::wstring(buf);
}

std::wstring formatFileStampNow()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    return formatFileStamp(st);
}

int64_t nowUnixMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string sqlUtf8(const std::wstring& s)
{
    return wideToUtf8(s);
}

} // namespace tbpp

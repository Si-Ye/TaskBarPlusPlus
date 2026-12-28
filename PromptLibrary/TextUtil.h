// TextUtil.h - UTF-8/UTF-16 helpers and prompt text normalization for PromptLibrary.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace tbpp {

// ---- UTF-8 / UTF-16 ----
// Lenient conversion: invalid sequences become U+FFFD.
std::string wideToUtf8(const std::wstring& s);
std::wstring utf8ToWide(const std::string& s);
// Strict conversion: returns false when input is not well-formed UTF-8 / UTF-16.
bool wideToUtf8Strict(const std::wstring& s, std::string& out);
bool utf8ToWideStrict(const std::string& s, std::wstring& out);

// ---- Whitespace / splitting ----
bool isSpaceChar(wchar_t c);
std::wstring trimWs(const std::wstring& s);
std::wstring toLowerAscii(std::wstring s);
bool iequalsAscii(const std::wstring& a, const std::wstring& b);
bool containsNul(const std::wstring& s);
bool containsControl(const std::wstring& s);
std::vector<std::wstring> splitWhitespace(const std::wstring& s);
// Tag editor uses CSV quoting for delimiters/quotes; legacy unquoted lists remain valid.
// splitTags(joinTags(tags)) preserves each individual tag.
std::vector<std::wstring> splitTags(const std::wstring& s);
std::wstring joinTags(const std::vector<std::wstring>& tags);
std::vector<std::wstring> normalizeTags(const std::vector<std::wstring>& raw, std::wstring* err = nullptr);
std::wstring normalizeCategory(const std::wstring& raw, std::wstring* err = nullptr);

// ---- Limits / validation ----
constexpr size_t kMaxTitleUnits = 200;
constexpr size_t kMaxCategoryUnits = 60;
constexpr size_t kMaxTagUnits = 40;
constexpr size_t kMaxTagsPerPrompt = 20;
constexpr size_t kMaxContentUnits = 1000000;
constexpr size_t kMaxSourceAppUnits = 260;

// Validates and normalizes fields in place. When deriveTitle is true and the
// title is blank, a title is derived from the first non-empty content line.
bool normalizePromptFields(
    std::wstring& title,
    const std::wstring& content,
    std::wstring& category,
    std::vector<std::wstring>& tags,
    std::wstring& sourceApp,
    bool deriveTitle,
    std::wstring* err);

// ---- Search / display helpers ----
std::wstring escapeLikePattern(const std::wstring& s);
std::wstring firstLineTitle(const std::wstring& content, size_t maxUnits = 60);
std::wstring truncateUnits(const std::wstring& s, size_t maxUnits);
std::wstring replaceNewlinesForPreview(const std::wstring& s);
std::wstring formatLocalTime(int64_t unixMs, const wchar_t* fmt);
std::wstring formatFileStamp(const SYSTEMTIME& st);
std::wstring formatFileStampNow();
int64_t nowUnixMs();

// Converts a wide string to a UTF-8 std::string and back safely for SQLite binds.
std::string sqlUtf8(const std::wstring& s);

} // namespace tbpp

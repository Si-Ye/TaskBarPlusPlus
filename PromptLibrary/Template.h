// Template.h - prompt variable template rendering ({{date}}, {{time}}, {{datetime}}, {{selection}}).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace tbpp {

struct TemplateContext {
    SYSTEMTIME now{};             // local time used for date/time variables
    std::wstring selection;       // captured/editor selection text
    bool hasSelection = false;    // when false, {{selection}} expands to empty string
};

// Rendering rules:
//   {{date}}      -> YYYY-MM-DD
//   {{time}}      -> HH:MM:SS
//   {{datetime}}  -> YYYY-MM-DD HH:MM:SS
//   {{selection}} -> selection text (raw, never re-scanned for variables); empty when no selection
//   \{{           -> literal "{{" (backslash consumed, so \{{date}} renders as {{date}})
//   \\{{date}}    -> backslash followed by the expanded date
//   Unknown {{name}}, malformed or unterminated "{{" sequences are copied verbatim.
//   Other backslashes, including UNC paths and code, are copied verbatim.
// Names are ASCII letters/digits/underscore, optionally padded with spaces ({{ date }}).
// Variable names are matched case-insensitively (ASCII).
// Bound expansion of repeated selection variables. Never return a partial prompt.
constexpr size_t kMaxRenderedChars = 4u * 1024u * 1024u;
std::wstring renderTemplate(const std::wstring& tpl, const TemplateContext& ctx, bool* tooLong = nullptr);

std::wstring formatDate(const SYSTEMTIME& st);
std::wstring formatTime(const SYSTEMTIME& st);
std::wstring formatDateTime(const SYSTEMTIME& st);

} // namespace tbpp

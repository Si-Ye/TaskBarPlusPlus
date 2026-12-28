// MarkdownPreview.h - safe, read-only Markdown preview rendered into a RichEdit 4.1 (Msftedit) control.
// No external content is loaded: images render as "[图片：alt]", links render as plain
// "text (url)" text (auto URL detection is disabled), and raw HTML is shown literally.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include "GuiTheme.h"

namespace tbpp {

// Preview truncation limit in UTF-16 code units.
const size_t kMarkdownPreviewLimit = 200000;

// Loads Msftedit.dll on first use. Returns true when the "RICHEDIT50W" window class is available.
bool ensureRichEditLoaded();

// Window class name to use for the preview control once ensureRichEditLoaded() succeeded
// ("RICHEDIT50W"), or nullptr when unavailable.
const wchar_t* richEditWindowClass();

// Clears and renders markdown into hRich (expected to be a read-only RICHEDIT50W control).
// Leaves the control read-only and scrolls back to the top. Text content is plain text;
// no external resources are requested or loaded.
void renderMarkdownPreview(HWND hRich, const std::wstring& markdown, const ColorScheme& scheme, int dpi);

} // namespace tbpp

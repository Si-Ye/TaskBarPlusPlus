#pragma once
#include <windows.h>
#include <string>

namespace tbpp
{

constexpr size_t kMaxCaptureChars = 1000000;

struct Destination
{
    HWND window = nullptr;
    HWND focus = nullptr;
    DWORD pid = 0;
    DWORD thread = 0;
    bool valid() const;
};

Destination identifyDestination(HWND window, DWORD expectedPid = 0);
bool copyText(HWND owner, const std::wstring &text);
enum class PasteResult
{
    Pasted,
    Copied,
    Unavailable,
    Failed
};
PasteResult pasteText(HWND owner, const Destination &destination, const std::wstring &text);

enum class CaptureMethod
{
    None,
    Uia,
    NativeEdit
};
struct CaptureResult
{
    CaptureMethod method = CaptureMethod::None;
    std::wstring text;
    std::wstring sourceApp;
    DWORD sourcePid = 0;
    bool truncated = false;
    std::wstring detail;
};

// Only an explicit selection capture reads the source. Never simulate Copy.
CaptureResult captureSelectionText(const Destination &target, bool enableUia = true);
CaptureResult readTextForDraft(HWND owner);

} // namespace tbpp

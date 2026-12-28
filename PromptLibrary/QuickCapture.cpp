#include "QuickCapture.h"
#include "NativeEdit.h"
#include "TextUtil.h"
#include <UIAutomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <vector>

namespace tbpp
{
namespace
{
using Microsoft::WRL::ComPtr;

bool isClass(HWND window, const wchar_t *name)
{
    wchar_t actual[128]{};
    return window && GetClassNameW(window, actual, _countof(actual)) && !_wcsicmp(actual, name);
}

HWND focusedChild(HWND window, DWORD thread)
{
    GUITHREADINFO info{sizeof(info)};
    if (GetGUIThreadInfo(thread, &info) && info.hwndFocus && GetAncestor(info.hwndFocus, GA_ROOT) == window)
        return info.hwndFocus;
    return nullptr;
}

bool isPassword(HWND focus)
{
    return (isClass(focus, L"Edit") || isClass(focus, L"RichEdit20W") ||
            isClass(focus, L"RichEdit20A") || isClass(focus, L"RICHEDIT50W")) &&
           (GetWindowLongPtrW(focus, GWL_STYLE) & ES_PASSWORD);
}

std::wstring processImageStem(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t path[1024]{};
    DWORD size = _countof(path);
    bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    if (!ok)
        return {};
    std::wstring name(path, size);
    auto slash = name.find_last_of(L"\\/");
    if (slash != name.npos)
        name.erase(0, slash + 1);
    auto ext = name.find_last_of(L'.');
    if (ext != name.npos)
        name.resize(ext);
    return name;
}

bool nativeSelection(HWND edit, std::wstring &text)
{
    if (!isClass(edit, L"Edit") || isPassword(edit))
        return false;
    DWORD first = 0, last = 0;
    DWORD_PTR result = 0;
    constexpr UINT flags = SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT;
    if (!SendMessageTimeoutW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last), flags,
                             300, &result) ||
        first >= last)
        return false;
    if (last > kMaxCaptureChars + 1)
        return false;
    std::vector<wchar_t> prefix(last + 1);
    if (!SendMessageTimeoutW(edit, WM_GETTEXT, prefix.size(), reinterpret_cast<LPARAM>(prefix.data()), flags, 300,
                             &result) ||
        result < last)
        return false;
    text.assign(prefix.data() + first, last - first);
    return true;
}

bool selectedText(const Destination &target, std::wstring &text)
{
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return false;
    ComPtr<IUIAutomation2> timed;
    if (SUCCEEDED(uia.As(&timed)))
    {
        timed->put_ConnectionTimeout(800);
        timed->put_TransactionTimeout(800);
    }
    ComPtr<IUIAutomationElement> el;
    if (GetForegroundWindow() == target.window)
        uia->GetFocusedElement(&el);
    if (!el && target.focus)
        uia->ElementFromHandle(target.focus, &el);
    if (!el)
        return false;
    BOOL password = TRUE;
    int pid = 0;
    if (FAILED(el->get_CurrentProcessId(&pid)) || static_cast<DWORD>(pid) != target.pid ||
        FAILED(el->get_CurrentIsPassword(&password)) || password)
        return false;
    ComPtr<IUIAutomationTextPattern> pattern;
    if (FAILED(el->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) || !pattern)
        return false;
    ComPtr<IUIAutomationTextRangeArray> ranges;
    if (FAILED(pattern->GetSelection(&ranges)) || !ranges)
        return false;
    int count = 0;
    if (FAILED(ranges->get_Length(&count)) || count > 512)
        return false;
    for (int i = 0; i < count && text.size() <= kMaxCaptureChars; ++i)
    {
        ComPtr<IUIAutomationTextRange> range;
        if (FAILED(ranges->GetElement(i, &range)) || !range)
            return false;
        BSTR str = nullptr;
        if (FAILED(range->GetText(static_cast<int>(kMaxCaptureChars + 1 - text.size()), &str)))
            return false;
        if (str)
        {
            text.append(str, SysStringLen(str));
            SysFreeString(str);
        }
    }
    return !text.empty() && !containsNul(text);
}
} // namespace

bool Destination::valid() const
{
    DWORD current = 0;
    DWORD focusPid = 0;
    return window && thread && pid && GetWindowThreadProcessId(window, &current) == thread && current == pid &&
           IsWindowVisible(window) && !IsIconic(window) &&
           (!focus || (GetWindowThreadProcessId(focus, &focusPid) != 0 && focusPid == pid &&
                       GetAncestor(focus, GA_ROOT) == window));
}

Destination identifyDestination(HWND window, DWORD expectedPid)
{
    Destination result;
    if (!window || window == GetShellWindow() || window == GetDesktopWindow() || isClass(window, L"Shell_TrayWnd") ||
        isClass(window, L"Shell_SecondaryTrayWnd") || isClass(window, L"Progman") || isClass(window, L"WorkerW") ||
        isClass(window, L"TBPPPromptLibraryWnd") || isClass(window, L"TrafficMonitor_r7XZaS4p") ||
        isClass(window, L"TrafficMonitor_TaskBarPlusPlus"))
        return {};
    result.window = window;
    result.thread = GetWindowThreadProcessId(window, &result.pid);
    if (expectedPid && expectedPid != result.pid)
        return {};
    if (result.pid == GetCurrentProcessId())
        return {};
    result.focus = focusedChild(window, result.thread);
    if (!result.valid() || isPassword(result.focus))
        return {};
    return result;
}

CaptureResult captureSelectionText(const Destination &target, bool enableUia)
{
    CaptureResult result;
    if (!target.valid() || isPassword(target.focus))
    {
        result.detail = L"no-safe-target";
        return result;
    }
    result.sourcePid = target.pid;
    result.sourceApp = processImageStem(target.pid);
    if (nativeSelection(target.focus, result.text))
        result.method = CaptureMethod::NativeEdit;
    else if (enableUia && selectedText(target, result.text))
        result.method = CaptureMethod::Uia;
    else
    {
        result.text.clear();
        result.detail = L"no-accessible-selection";
    }
    if (result.text.size() > kMaxCaptureChars)
    {
        result.truncated = true;
        result.text.clear();
        result.method = CaptureMethod::None;
        result.detail = L"selection-too-long";
    }
    return result;
}

CaptureResult readTextForDraft(HWND owner)
{
    CaptureResult result;
    result.sourceApp = L"剪贴板";
    if (!OpenClipboard(owner))
    {
        result.detail = L"busy";
        return result;
    }
    auto data = GetClipboardData(CF_UNICODETEXT);
    if (data)
    {
        const auto capacity = GlobalSize(data) / sizeof(wchar_t);
        auto text = static_cast<const wchar_t *>(GlobalLock(data));
        if (text)
        {
            size_t size = wcsnlen_s(text, std::min<size_t>(capacity, kMaxCaptureChars + 1));
            result.truncated = size > kMaxCaptureChars || size == capacity;
            if (!result.truncated)
                result.text.assign(text, size);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return result;
}

bool copyText(HWND owner, const std::wstring &text)
{
    if (!IsWindow(owner) || text.empty() || containsNul(text))
        return false;
    const SIZE_T size = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!data)
        return false;
    void *out = GlobalLock(data);
    if (!out)
    {
        GlobalFree(data);
        return false;
    }
    memcpy(out, text.c_str(), size);
    GlobalUnlock(data);
    bool copied = false;
    if (OpenClipboard(owner))
    {
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
    }
    if (!copied)
        GlobalFree(data);
    return copied;
}

PasteResult pasteText(HWND owner, const Destination &target, const std::wstring &text)
{
    // The foreground application may have changed since the user opened the list.
    // Never synthesize input unless the original process and control still match.
    if (!target.valid() || !target.focus || isPassword(target.focus) ||
        (GetForegroundWindow() != owner && GetForegroundWindow() != target.window))
        return PasteResult::Unavailable;
    if (GetForegroundWindow() != target.window)
    {
        if (!SetForegroundWindow(target.window))
            return PasteResult::Unavailable;
        // Activation across input queues is asynchronous. A bounded no-op
        // gives the requested window time to restore its focused child.
        DWORD_PTR ignored{};
        SendMessageTimeoutW(target.window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 150, &ignored);
    }
    auto matches = [&] {
        return target.valid() && GetForegroundWindow() == target.window &&
               focusedChild(target.window, target.thread) == target.focus && !isPassword(target.focus);
    };
    if (!matches())
        return PasteResult::Unavailable;
    if (isClass(target.focus, L"Edit"))
    {
        return detail::replaceEditSelection(target.focus, text, matches) ? PasteResult::Pasted
                                                                         : PasteResult::Unavailable;
    }
    if (!copyText(owner, text))
        return PasteResult::Failed;
    DWORD sequence = GetClipboardSequenceNumber();
    for (int key : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN})
    {
        if (GetAsyncKeyState(key) & 0x8000)
            return PasteResult::Copied;
    }
    if (!matches() || sequence != GetClipboardSequenceNumber())
        return PasteResult::Copied;
    INPUT keys[4]{};
    const WORD codes[] = {VK_CONTROL, 'V', 'V', VK_CONTROL};
    for (int i = 0; i < 4; ++i)
    {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = codes[i];
        if (i >= 2)
            keys[i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    return SendInput(4, keys, sizeof(INPUT)) == 4 ? PasteResult::Pasted : PasteResult::Copied;
}

} // namespace tbpp

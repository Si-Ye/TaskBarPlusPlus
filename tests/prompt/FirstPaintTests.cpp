// Link the real release panel objects into this test process. Observe only our
// own GUI thread on a dedicated non-input desktop. No cross-process hook.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <ole2.h>
#include <cstdio>
#include <filesystem>
#include <string>
#include "AppMessages.h"
#include "Gui.h"
#include "resource.h"

namespace {
constexpr UINT kCheck = WM_APP + 317;
HWND panel{};
bool checked{}, passed{}, firstSeen{}, editor{};
unsigned paints{}, childPaints{}, changes{};
RECT initial{};
DWORD firstCloak = 0xffffffff, finalCloak = 0xffffffff;
COLORREF firstColor = CLR_INVALID;
bool dark{};

LRESULT CALLBACK onQueuedMessage(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && wp == PM_REMOVE && panel && !checked)
    {
        auto& e = *reinterpret_cast<MSG*>(lp);
        if (e.hwnd == panel && e.message == kCheck) {
            // WH_CALLWNDPROCRET observes synchronous sends, not a posted
            // message. Check at dequeue, before any deferred paint.
            e.message = WM_NULL;
            SendMessageW(panel, kCheck, 0, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK observe(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION)
    {
        auto& e = *reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (!panel && e.message == WM_CREATE)
        {
            WCHAR name[64]{};
            if (GetClassNameW(e.hwnd, name, 64) && !wcscmp(name, tbpp::kWindowClass))
            {
                panel = e.hwnd;
                std::printf("created; posted first marker=%d\n", PostMessageW(panel, kCheck, 0, 0));
                std::fflush(stdout);
            }
        }
        if (panel && e.hwnd == panel)
        {
            if (e.message == WM_WINDOWPOSCHANGED && IsWindowVisible(panel))
            {
                RECT r{};
                GetWindowRect(panel, &r);
                if (!firstSeen)
                {
                    firstSeen = true;
                    initial = r;
                }
                else if (!EqualRect(&initial, &r)) ++changes;
            }
            if (e.message == WM_PAINT && IsWindowVisible(panel) && !paints++)
            {
                DwmGetWindowAttribute(panel, DWMWA_CLOAKED, &firstCloak, sizeof(firstCloak));
                HDC dc = GetDC(panel);
                firstColor = GetPixel(dc, 10, 10);
                ReleaseDC(panel, dc);
            }
            if (e.message == kCheck)
            {
                DwmGetWindowAttribute(panel, DWMWA_CLOAKED, &finalCloak, sizeof(finalCloak));
                const bool focus = GetFocus() == GetDlgItem(panel, editor ? IDC_TITLE : IDC_SEARCH);
                std::printf("first=%ldx%ld changes=%u paints=%u children=%u focus=%d "
                            "firstCloak=%#lx finalCloak=%#lx firstRGB=%#lx\n",
                            initial.right-initial.left, initial.bottom-initial.top, changes, paints, childPaints,
                            focus, firstCloak, finalCloak, firstColor);
                std::fflush(stdout);
                checked = true;
                const bool color = firstColor != CLR_INVALID && (dark ?
                    GetRValue(firstColor) < 100 : GetRValue(firstColor) > 180 && GetRValue(firstColor) < 255);
                passed = firstSeen && !changes && paints && childPaints && focus && color &&
                         firstCloak != 0xffffffff && (firstCloak & DWM_CLOAKED_APP) &&
                         finalCloak != 0xffffffff && !(finalCloak & DWM_CLOAKED_APP);
                PostMessageW(panel, WM_CLOSE, 0, 0);
            }
        }
        else if (panel && e.message == WM_PAINT && IsChild(panel, e.hwnd) && IsWindowVisible(e.hwnd))
            ++childPaints;
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) return 2;
    dark = !wcscmp(argv[1], L"dark");
    editor = !wcscmp(argv[2], L"new");
    SetEnvironmentVariableW(L"TBPP_THEME", argv[1]);
    const auto name = L"TBPP.FirstPaint." + std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(GetTickCount64());
    const auto dir = std::filesystem::temp_directory_path() / name;
    if (!std::filesystem::create_directory(dir)) return 3;
    auto desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 4;
    if (FAILED(OleInitialize(nullptr))) return 5;
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROCRET, observe, nullptr, GetCurrentThreadId());
    HHOOK queue = SetWindowsHookExW(WH_GETMESSAGE, onQueuedMessage, nullptr, GetCurrentThreadId());
    if (!hook || !queue) return 6;
    auto rc = tbpp::runGuiApp(GetModuleHandleW(nullptr), (dir / L"synthetic.db").wstring(), nullptr,
                              editor ? tbpp::OpenMode::New : tbpp::OpenMode::Browse, {}, {});
    UnhookWindowsHookEx(hook);
    UnhookWindowsHookEx(queue);
    OleUninitialize();
    for (const wchar_t* file : {L"synthetic.db", L"synthetic.db-wal", L"synthetic.db-shm",
                                L"synthetic.db-journal", L"synthetic.db.lock"})
        std::filesystem::remove(dir / file);
    RemoveDirectoryW(dir.c_str());
    return !rc && checked && passed ? 0 : 1;
}

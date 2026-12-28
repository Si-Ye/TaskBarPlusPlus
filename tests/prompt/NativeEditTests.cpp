// Real Win32 Edit controls in an invisible test window. No user input,
// foreground activation or clipboard access. Parent/foreground guards are
// separately exercised by tests/qa/native_transfer.py.
#include "NativeEdit.h"
#include <cstdio>
#include <vector>

namespace
{
int checks{}, failures{};
void check(bool pass, const char *name)
{
    ++checks;
    if (!pass)
    {
        ++failures;
        std::printf("FAIL %s\n", name);
    }
}
std::wstring read(HWND h)
{
    std::vector<wchar_t> data(GetWindowTextLengthW(h) + 1);
    return GetWindowTextW(h, data.data(), static_cast<int>(data.size())) ? data.data() : L"";
}
} // namespace

int main()
{
    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 300, 100, nullptr, nullptr, nullptr, nullptr);
    HWND edit = CreateWindowExW(0, L"EDIT", L"before SELECTED after", WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL,
                               0, 0, 285, 92, parent, nullptr, nullptr, nullptr);
    if (!parent || !edit)
        return 2;
    const auto sameTarget = [] { return true; };
    const auto original = read(edit);
    using tbpp::detail::replaceEditSelection;
    SendMessageW(edit, EM_SETSEL, 7, 15);
    check(!replaceEditSelection(edit, L"test", [] { return false; }) && read(edit) == original, "target changed");
    SendMessageW(edit, EM_SETLIMITTEXT, original.size(), 0);
    check(!replaceEditSelection(edit, L"123456789", sameTarget) && read(edit) == original, "reject partial insert");
    check(replaceEditSelection(edit, L"12345678", sameTarget) && read(edit) == L"before 12345678 after", "exact fit");
    SendMessageW(edit, EM_UNDO, 0, 0);
    check(read(edit) == original, "undo selection change");
    SendMessageW(edit, EM_SETLIMITTEXT, 1000000, 0);
    SendMessageW(edit, EM_SETSEL, 7, 15);
    const std::wstring body = L"中文\r\nA+B ✓ 🎵\r\n{{date}}";
    check(replaceEditSelection(edit, body, sameTarget) && read(edit) == L"before " + body + L" after",
          "surrounding text and CRLF preserved");
    const std::wstring huge(85000, L'测');
    SendMessageW(edit, EM_SETSEL, 0, -1);
    check(replaceEditSelection(edit, huge, sameTarget) && read(edit) == huge, "long document");
    SendMessageW(edit, EM_SETSEL, 75000, 75005);
    check(replaceEditSelection(edit, L"替换", sameTarget) &&
          read(edit) == huge.substr(0, 75000) + L"替换" + huge.substr(75005), "32-bit selection");
    SendMessageW(edit, EM_SETREADONLY, TRUE, 0);
    check(!replaceEditSelection(edit, L"x", sameTarget), "read only");
    EnableWindow(edit, FALSE);
    check(!replaceEditSelection(edit, L"x", sameTarget), "disabled");
    HWND password = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_PASSWORD, 0, 0, 120, 20, parent, nullptr, nullptr, nullptr);
    check(password && !replaceEditSelection(password, L"x", sameTarget), "password");
    HWND single = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 120, 20, parent, nullptr, nullptr, nullptr);
    check(single && !replaceEditSelection(single, body, sameTarget), "do not drop newlines");
    DestroyWindow(parent);
    std::printf("Native Edit: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

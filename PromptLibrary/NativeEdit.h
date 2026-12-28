#pragma once
#include <windows.h>
#include <string>

namespace tbpp::detail
{
// Edit controls can accept only a prefix of EM_REPLACESEL, even though the
// message succeeds. Verify capacity first and recheck focus after the probes.
// This path never needs keyboard input or the clipboard.
template <class StillFocused>
bool replaceEditSelection(HWND edit, const std::wstring &text, StillFocused stillFocused)
{
    wchar_t name[32]{};
    if (!edit || !GetClassNameW(edit, name, _countof(name)) || _wcsicmp(name, L"Edit") ||
        !IsWindowEnabled(edit) || text.empty() || text.find(L'\0') != std::wstring::npos)
        return false;
    const auto style = GetWindowLongPtrW(edit, GWL_STYLE);
    if ((style & (ES_PASSWORD | ES_READONLY)) ||
        (!(style & ES_MULTILINE) && text.find_first_of(L"\r\n") != std::wstring::npos) ||
        ((style & ES_NUMBER) && text.find_first_not_of(L"0123456789") != std::wstring::npos))
        return false;
    constexpr UINT flags = SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT;
    DWORD_PTR length{}, limit{}, ignored{};
    DWORD first{}, last{};
    if (!SendMessageTimeoutW(edit, EM_GETLIMITTEXT, 0, 0, flags, 180, &limit) ||
        !SendMessageTimeoutW(edit, WM_GETTEXTLENGTH, 0, 0, flags, 180, &length) ||
        !SendMessageTimeoutW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last),
                             flags, 180, &ignored) ||
        first > last || last > length || length - (last - first) + text.size() > limit || !stillFocused())
        return false;
    return SendMessageTimeoutW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()), flags, 500,
                               &ignored) != 0;
}
} // namespace tbpp::detail

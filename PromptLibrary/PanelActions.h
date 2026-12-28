#pragma once
#include "PromptStore.h"
#include <windows.h>

namespace tbpp
{

bool manageLibrary(HWND owner, PromptStore &store, const std::wstring &path, int command, std::wstring &feedback);
bool recoverLibrary(HWND owner, PromptStore &store, const std::wstring &path, const std::wstring &error);
int showChoices(HWND owner, const wchar_t *heading, const std::wstring &body, const wchar_t *first,
                const wchar_t *second = nullptr, const wchar_t *third = nullptr);

} // namespace tbpp
